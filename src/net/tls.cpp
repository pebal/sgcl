//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/tls.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/socket.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/tls/detail/ech.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/impl.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/revocation.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls/detail/session.h>
#include <src/net/tls/detail/signature.h>
#include <src/net/tls/detail/types.h>
#include <src/net/tls/error_state.h>

#include <sgcl/net/tls.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/net/tls/error.h>
#include <src/net/connection_state.h>
#include <src/net/tls/detail/session_state.h>
#include <src/net/tls/detail/impl_state.h>
#include <src/net/tls/detail/revocation_state.h>
#include <src/net/tls_state.h>
#include <src/net/detail/thrown.h>
#include <src/crypto/pkcs12_state.h>
#include <src/crypto/x509_state.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include <atomic>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::tls {
    namespace detail {
        expected<FetchedStaple, io::error> check_staple(const IdentityState& st, span<const byte> der) noexcept {
            auto fail = [](const string& why) {
                return io::error(crypto::errc::verification, "identity", why);
            };
            auto resp = crypto::x509::ocsp_response::parse(der);
            if (!resp) {
                return unexpected(io::error(resp.error().code(), "identity", resp.error().message()));
            }
            const auto& leaf = st.certificates[0];
            optional<crypto::x509::ocsp_single_response> single;
            if (st.certificates.size() > 1) {
                auto v = resp->verify(leaf, st.certificates[1]);
                if (!v) {
                    return unexpected(fail(v.error().message()));
                }
                single = *v;
            } else {
                if (resp->status() != crypto::x509::ocsp_response_status::successful) {
                    return unexpected(fail(string("an OCSP response that is not successful")));
                }
                for (const auto& r : resp->responses()) {
                    if (r.serial_number == leaf.serial_number()) {
                        single = r;
                        break;
                    }
                }
                if (!single) {
                    return unexpected(fail(string("an OCSP response without a status of the leaf")));
                }
            }
            FetchedStaple f;
            f.der = vector<byte>(der.data(), der.data() + der.size());
            f.this_update = single->this_update.unix_seconds();
            f.next_update = single->next_update ? single->next_update->unix_seconds() : 0;
            return f;
        }

        bool read_key(IdentityKey& k, std::string_view label, span<const byte> der) noexcept {
            if (label == "PRIVATE KEY") {
                if (auto e = crypto::ed25519::private_key::from_pkcs8_der(der)) {
                    k.ed25519.emplace(std::move(*e));
                    return true;
                }
                if (auto e = crypto::ed448::private_key::from_pkcs8_der(der)) {
                    k.ed448.emplace(std::move(*e));
                    return true;
                }
                if (auto p = crypto::p256::private_key::from_pkcs8_der(der)) {
                    k.p256.emplace(std::move(*p));
                    return true;
                }
                if (auto p = crypto::p384::private_key::from_pkcs8_der(der)) {
                    k.p384.emplace(std::move(*p));
                    return true;
                }
                if (auto p = crypto::p521::private_key::from_pkcs8_der(der)) {
                    k.p521.emplace(std::move(*p));
                    return true;
                }
                if (auto r = crypto::rsa::private_key::from_pkcs8_der(der)) {
                    k.rsa.emplace(std::move(*r));
                    return true;
                }
                return false;
            }
            if (label == "EC PRIVATE KEY") {
                if (auto p = crypto::p256::private_key::from_sec1_der(der)) {
                    k.p256.emplace(std::move(*p));
                    return true;
                }
                if (auto p = crypto::p384::private_key::from_sec1_der(der)) {
                    k.p384.emplace(std::move(*p));
                    return true;
                }
                if (auto p = crypto::p521::private_key::from_sec1_der(der)) {
                    k.p521.emplace(std::move(*p));
                    return true;
                }
                return false;
            }
            if (label == "RSA PRIVATE KEY") {
                if (auto r = crypto::rsa::private_key::from_pkcs1_der(der)) {
                    k.rsa.emplace(std::move(*r));
                    return true;
                }
            }
            return false;
        }

        bool key_matches(const IdentityKey& k, const crypto::x509::certificate& leaf) noexcept {
            static constexpr uint8_t probe[] = "sgcl::net::tls identity";
            const auto content = tls::detail::bytes_of(probe, sizeof probe);
            std::vector<byte> sig;
            tls::detail::Builder w(sig);
            uint16_t scheme = 0;
            if (k.ed25519) {
                scheme = uint16_t(tls::detail::SignatureScheme::ed25519);
                tls::detail::sign(w, scheme, *k.ed25519, content);
            } else if (k.ed448) {
                scheme = uint16_t(tls::detail::SignatureScheme::ed448);
                tls::detail::sign(w, scheme, *k.ed448, content);
            } else if (k.p256) {
                scheme = uint16_t(tls::detail::SignatureScheme::ecdsa_secp256r1_sha256);
                tls::detail::sign(w, scheme, *k.p256, content);
            } else if (k.p384) {
                scheme = uint16_t(tls::detail::SignatureScheme::ecdsa_secp384r1_sha384);
                tls::detail::sign(w, scheme, *k.p384, content);
            } else if (k.p521) {
                scheme = uint16_t(tls::detail::SignatureScheme::ecdsa_secp521r1_sha512);
                tls::detail::sign(w, scheme, *k.p521, content);
            } else if (k.rsa) {
                // a key whose signature does not verify under its own public
                // key (one that passed the reader's checks, a p that is no
                // prime among them) signs nothing: not the leaf's, as the
                // match below would say (DESIGN 1151; before, crypto's
                // std::runtime_error ended the program through this noexcept)
                scheme = uint16_t(tls::detail::SignatureScheme::rsa_pss_rsae_sha256);
                if (!tls::detail::sign(w, scheme, *k.rsa, content)) {
                    return false;
                }
            } else {
                return false;
            }
            return tls::detail::verify(scheme, leaf.public_key(), content, tls::detail::bytes_of(sig.data(), sig.size())).has_value();
        }

        // crypto's answer of a key whose padding does not read under the
        // password (RULES 14.32), as an io::error of op "identity": what
        // from_pem's password form gives for every refusal after the
        // decryption
        io::error wrong_password() noexcept {
            const crypto::error e = crypto::detail::wrong_password_error({});
            return io::error(e.code(), "identity", e.message());
        }
    }

    expected<identity, io::error> identity::from_pem(string_view certificate_chain_pem, span<const byte> key_pem) noexcept {
        return _from_pem(certificate_chain_pem, key_pem, nullptr);
    }

    expected<identity, io::error> identity::from_pem(string_view certificate_chain_pem, span<const byte> key_pem,
                                                     span<const byte> password) noexcept {
        return _from_pem(certificate_chain_pem, key_pem, &password);
    }

    expected<identity, io::error> identity::_from_pem(string_view certificate_chain_pem, span<const byte> key_pem,
                                                      const span<const byte>* password) noexcept {
        auto s = make_tracked<detail::IdentityState>();
        s->key = std::make_unique<detail::IdentityKey>();
        auto blocks = encoding::pem::parse_all(certificate_chain_pem);
        if (!blocks) {
            return unexpected(_error("the certificate chain is not PEM"));
        }
        for (auto& b : *blocks) {
            if (b.type() != "CERTIFICATE") {
                continue;
            }
            auto c = crypto::x509::certificate::parse(b.bytes().as_slice());
            if (!c) {
                return unexpected(_error("a certificate of the chain does not parse"));
            }
            s->certificates.push_back(std::move(*c));
        }
        if (s->certificates.empty()) {
            return unexpected(_error("no certificate in the chain"));
        }
        auto block = password ? crypto::detail::read_key_pem(key_pem, *password, crypto::pkcs8::options()) : crypto::detail::read_key_pem(key_pem);
        if (!block) {
            return unexpected(io::error(block.error().code(), "identity", block.error().message()));
        }
        // a key a password decrypted, which no MAC authenticated: every
        // refusal after the decryption answers as a padding that does not
        // read, so that no answer tells a padding that read by chance from
        // one that did not (RULES 14.32; a key of another kind, or not the
        // leaf's, under the right password reads so too)
        if (!detail::read_key(*s->key, block->label, span<const byte>(block->der))) {
            return unexpected(block->decrypted ? detail::wrong_password()
                                               : _error("no private key of a kind TLS 1.3 signs with (Ed25519, Ed448, P-256, P-384, P-521, RSA)"));
        }
        if (!detail::key_matches(*s->key, s->certificates[0])) {
            return unexpected(block->decrypted ? detail::wrong_password() : _error("the private key is not the leaf certificate's"));
        }
        return identity(std::move(s));
    }

    expected<identity, io::error> identity::from_pkcs12(const crypto::pkcs12& file) noexcept {
        // the key under the file's gate first: a closed file is the error,
        // never a throw through this noexcept frame (DESIGN 1035 round 2),
        // and a file whose state dies in the sweep running this thread's
        // destructor answers closed before anything of it is read (DESIGN
        // 1035 round 3; RULES 3.8)
        auto pkcs8 = crypto::detail::pkcs8_of(file);
        if (!pkcs8 && pkcs8.error().code() == crypto::errc::closed) {
            return unexpected(io::error(pkcs8.error().code(), "identity", pkcs8.error().message()));
        }
        if (file.key_kind() == crypto::x509::key_kind::none || file.certificates().empty()) {
            return unexpected(_error("a PKCS #12 file without a key and its certificate"));
        }
        if (!pkcs8) {
            return unexpected(io::error(pkcs8.error().code(), "identity", pkcs8.error().message()));
        }
        // a file read without a MAC (pkcs12::options::allow_no_mac) in which
        // anything was decrypted (the key, or a certificate bag: the match
        // reads the leaf, which may be such plaintext; review R1): nothing
        // authenticated the decrypted bytes, so every refusal of the key
        // answers as parse's own refusals after a decryption do, one answer
        // (RULES 14.32; DESIGN 849, 1062). The cost: a key of another kind,
        // or another certificate's key, in such a file reads as a wrong
        // password; the same file with a MAC names it, and so does a file in
        // which nothing was decrypted (no oracle: the specific error, RULES
        // §5 "Damaged data")
        const bool unauthenticated = crypto::detail::decrypted_unauthenticated(file);
        auto refused = [&](const char* what) -> io::error {
            if (!unauthenticated) {
                return _error(what);
            }
            const crypto::error e = crypto::detail::unauthenticated_key_error();
            return io::error(e.code(), "identity", e.message());
        };
        auto s = make_tracked<detail::IdentityState>();
        s->key = std::make_unique<detail::IdentityKey>();
        s->certificates = file.certificates();
        if (!detail::read_key(*s->key, "PRIVATE KEY", span<const byte>(*pkcs8))) {
            return unexpected(refused("no private key of a kind TLS 1.3 signs with (Ed25519, Ed448, P-256, P-384, P-521, RSA)"));
        }
        if (!detail::key_matches(*s->key, s->certificates[0])) {
            return unexpected(refused("the private key is not the leaf certificate's"));
        }
        return identity(std::move(s));
    }

    // A refusal lets the key's clone go at once (its kinds zero their
    // bytes as they go), never with the state at its sweep: the state is
    // held by a tracked_ptr here, so its destructor waits for the collector
    // (RULES 3.17; DESIGN 1082 B). from_pem and from_pkcs12 hold theirs by
    // the unique_ptr of make_tracked until the identity is made, so a
    // refusal there destroys the state, and the key with it, at the return
    expected<identity, io::error> identity::_with_key(const crypto::x509::chain& certificates, const tracked_ptr<detail::IdentityState>& s) {
        if (certificates.empty()) {
            s->key.reset();
            return unexpected(_error("no certificate in the chain"));
        }
        s->certificates = certificates;
        if (!detail::key_matches(*s->key, s->certificates[0])) {
            s->key.reset();
            return unexpected(_error("the private key is not the leaf certificate's"));
        }
        return identity(s);
    }

    namespace {
        // A state whose key is a clone of the program's key, in the slot of
        // its kind
        template<class K>
        tracked_ptr<detail::IdentityState> state_with(const K& key, optional<K> detail::IdentityKey::*slot) {
            auto s = make_tracked<detail::IdentityState>();
            s->key = std::make_unique<detail::IdentityKey>();
            ((*s->key).*slot).emplace(key.clone());
            return s;
        }
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::ed25519::private_key& key) {
        return _with_key(certificates, state_with(key, &detail::IdentityKey::ed25519));
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::ed448::private_key& key) {
        return _with_key(certificates, state_with(key, &detail::IdentityKey::ed448));
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::p256::private_key& key) {
        return _with_key(certificates, state_with(key, &detail::IdentityKey::p256));
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::p384::private_key& key) {
        return _with_key(certificates, state_with(key, &detail::IdentityKey::p384));
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::p521::private_key& key) {
        return _with_key(certificates, state_with(key, &detail::IdentityKey::p521));
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::rsa::private_key& key) {
        return _with_key(certificates, state_with(key, &detail::IdentityKey::rsa));
    }

    expected<identity, io::error> identity::_from_key(const crypto::x509::chain& certificates, const crypto::pkcs11::private_key& key) {
        if (certificates.empty()) {
            return unexpected(_error("no certificate in the chain"));
        }
        // the token's public half against the leaf's: no signature asked of
        // the token here (a card takes a tenth of a second and may need its PIN)
        if (!key.public_key().has_value() || !(key.public_key().value() == certificates[0].public_key().value())) {
            return unexpected(_error("the private key is not the leaf certificate's"));
        }
        auto s = make_tracked<detail::IdentityState>();
        s->key = std::make_unique<detail::IdentityKey>();
        s->certificates = certificates;
        s->token.emplace(key);
        return identity(std::move(s));
    }

    auto identity::certificates() const noexcept -> const crypto::x509::chain& {
        return _s->certificates;
    }

    auto identity::set_ocsp_staple(span<const byte> ocsp_response) const noexcept -> expected<void, io::error> {
        if (ocsp_response.empty()) {
            _s->staple.clear();
            return {};
        }
        auto f = detail::check_staple(*_s, ocsp_response);
        if (!f) {
            return unexpected(f.error());
        }
        _s->staple.set(std::vector<byte>(f->der.data(), f->der.data() + f->der.size()), f->this_update, f->next_update);
        return {};
    }

    auto identity::ocsp_staple() const noexcept -> vector<byte> {
        auto d = _s->staple.current(time::now().unix_seconds());
        return vector<byte>(d.data(), d.data() + d.size());
    }

    namespace detail {
        StapleHolder& IdentityAccess::staple(const identity& id) noexcept {
            return id._s->staple;
        }
    }

    void identity::close() noexcept {
        if (_s) {
            crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
        }
    }

    ech_key ech_key::generate(string_view public_name, const options& o) {
        if (!detail::ech_public_name_ok(public_name)) {
            throw std::invalid_argument("sgcl::net::tls::ech_key::generate: a public name that is no DNS name");
        }
        auto key = crypto::hpke::private_key::generate(o.kem);
        uint8_t id = 0;
        if (o.config_id) {
            id = *o.config_id;
        } else {
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&id), 1));
        }
        std::vector<uint32_t> suites;
        if (o.suites.empty()) {
            suites = {0x00010001, 0x00010002, 0x00010003};
        }
        for (const auto& x : o.suites) {
            if (x.aead == crypto::hpke::aead::export_only) {
                throw std::invalid_argument("sgcl::net::tls::ech_key::generate: an export_only suite seals no hello");
            }
            suites.push_back(uint32_t(x.kdf) << 16 | uint16_t(x.aead));
        }
        auto pub = key.public_key().bytes();
        auto config = detail::write_ech_config(id, uint16_t(o.kem), pub.as_slice(), suites, o.max_name_length, public_name);
        auto k = from_bytes(span<const byte>(config.data(), config.size()), span<const byte>(key.bytes()), o.retry);
        return *k;
    }

    expected<ech_key, io::error> ech_key::from_bytes(span<const byte> config, span<const byte> private_key, bool retry) noexcept {
        std::vector<byte> list;
        list.reserve(config.size() + 2);
        list.push_back(byte(config.size() >> 8));
        list.push_back(byte(config.size()));
        list.insert(list.end(), config.data(), config.data() + config.size());
        auto configs = detail::read_ech_configs(detail::bytes_of(list.data(), list.size()));
        if (!configs || configs->size() != 1 || !detail::ech_kem_known(configs->front().kem)) {
            return unexpected(io::error(crypto::errc::malformed, "ech key", string("not one ECHConfig of version 0xfe0d and a KEM of the module")));
        }
        auto s = make_tracked<detail::EchKeyState>();
        s->config = std::move(configs->front());
        auto key = crypto::hpke::private_key::from_bytes(crypto::hpke::kem(s->config.kem), private_key);
        if (!key) {
            return unexpected(io::error(crypto::errc::invalid_key, "ech key", string("a private key that does not read")));
        }
        auto pub = key->public_key().bytes();
        if (pub.size() != s->config.public_key.size() || !std::equal(pub.begin(), pub.end(), s->config.public_key.begin())) {
            return unexpected(io::error(crypto::errc::invalid_key, "ech key", string("a private key that is not the ECHConfig's")));
        }
        s->key = std::make_unique<crypto::hpke::private_key>(std::move(*key));
        s->retry = retry;
        return ech_key(std::move(s));
    }

    auto ech_key::config() const -> vector<byte> {
        return vector<byte>(_s->config.raw.data(), _s->config.raw.data() + _s->config.raw.size());
    }

    auto ech_key::private_key() const -> crypto::secret_bytes {
        const crypto::detail::KeyUse<const detail::EchKeyState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            throw std::logic_error("sgcl::net::tls::ech_key::private_key: the key is closed");
        }
        return _s->key->bytes();
    }

    void ech_key::close() noexcept {
        crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
    }

    uint8_t ech_key::config_id() const noexcept {
        return _s->config.id;
    }

    auto ech_key::public_name() const -> string {
        return string(std::string_view(_s->config.public_name));
    }

    bool ech_key::retry() const noexcept {
        return _s->retry;
    }

    namespace detail {
        std::vector<byte> ech_list_of(const vector<tls::ech_key>& keys, bool retry_only) noexcept {
            std::vector<byte> out(2);
            for (const auto& k : keys) {
                const auto& st = EchKeyAccess::state(k);
                if (retry_only && !st.retry) {
                    continue;
                }
                out.insert(out.end(), st.config.raw.begin(), st.config.raw.end());
            }
            out[0] = byte((out.size() - 2) >> 8);
            out[1] = byte(out.size() - 2);
            return out.size() == 2 ? std::vector<byte>() : out;
        }
    }

    session_cache::session_cache(size_t capacity) noexcept
    : _s(make_tracked<detail::SessionCacheState>(capacity)) {
    }

    size_t session_cache::size() const noexcept {
        return _s->size();
    }

    size_t session_cache::capacity() const noexcept {
        return _s->capacity;
    }

    void session_cache::clear() const noexcept {
        _s->clear();
    }

    session_cache::session_cache(sgcl::detail::FromWord, const tracked_ptr<detail::SessionCacheState>& w) noexcept
    : _s(w) {
    }

    ticket_keys::ticket_keys() noexcept
    : _s(make_tracked<detail::TicketKeyState>()) {
        _s->keys = std::make_unique<detail::TicketKeys>();
    }

    void ticket_keys::rotate() const noexcept {
        _s->keys->rotate();
    }

    void ticket_keys::close() noexcept {
        sgcl::detail::nonnull(_s)->keys->close();
    }

    revocation_cache::revocation_cache(size_t capacity) noexcept
    : _s(make_tracked<detail::RevocationCacheState>(capacity)) {
    }

    size_t revocation_cache::size() const noexcept {
        return _s->size();
    }

    size_t revocation_cache::capacity() const noexcept {
        return _s->capacity;
    }

    void revocation_cache::clear() const noexcept {
        _s->clear();
    }

    revocation_cache::revocation_cache(sgcl::detail::FromWord, const tracked_ptr<detail::RevocationCacheState>& w) noexcept
    : _s(w) {
    }

    namespace detail {
        TicketKeys& TicketKeysAccess::keys(const ticket_keys& k) noexcept {
            return *k._s->keys;
        }

        constinit std::mutex key_log_lock;

        // A signature of a key on a token by a scheme the identity offers
        // (token_identity_of): RSA-PSS with a salt of the digest's size, as
        // §4.2.3 asks, PKCS #1 v1.5 (a TLS 1.2 client's CertificateVerify),
        // ECDSA in DER over the scheme's hash, Ed25519 over the content;
        // false for an error of the token
        bool token_sign(const void* k, uint16_t scheme, const Bytes& content, Builder& out) {
            const auto& key = *static_cast<const crypto::pkcs11::private_key*>(k);
            using crypto::hash_id;
            expected<vector<byte>, crypto::error> s = unexpected(crypto::error(crypto::errc::unsupported));
            switch (SignatureScheme(scheme)) {
                case SignatureScheme::rsa_pss_rsae_sha256: s = key.sign_pss(hash_id::sha256, content); break;
                case SignatureScheme::rsa_pss_rsae_sha384: s = key.sign_pss(hash_id::sha384, content); break;
                case SignatureScheme::rsa_pss_rsae_sha512: s = key.sign_pss(hash_id::sha512, content); break;
                case SignatureScheme::rsa_pkcs1_sha256:
                case SignatureScheme::ecdsa_secp256r1_sha256: s = key.sign(hash_id::sha256, content); break;
                case SignatureScheme::rsa_pkcs1_sha384:
                case SignatureScheme::ecdsa_secp384r1_sha384: s = key.sign(hash_id::sha384, content); break;
                case SignatureScheme::rsa_pkcs1_sha512:
                case SignatureScheme::ecdsa_secp521r1_sha512: s = key.sign(hash_id::sha512, content); break;
                case SignatureScheme::ed25519: s = key.sign(content); break;
                default: break;
            }
            if (!s) {
                return false;
            }
            out.bytes(s->data(), s->size());
            return true;
        }

        // The schemes of a public key's kind, as identity_of gives a key of
        // the module of that kind (RSA: the PSS schemes whose digest and
        // salt the modulus holds)
        void schemes_of(ServerIdentity& id, const crypto::x509::public_key& pub) noexcept {
            switch (pub.kind()) {
                case crypto::x509::key_kind::ed25519: id.schemes = {uint16_t(SignatureScheme::ed25519)}; break;
                case crypto::x509::key_kind::ed448: id.schemes = {uint16_t(SignatureScheme::ed448)}; break;
                case crypto::x509::key_kind::p256: id.schemes = {uint16_t(SignatureScheme::ecdsa_secp256r1_sha256)}; break;
                case crypto::x509::key_kind::p384: id.schemes = {uint16_t(SignatureScheme::ecdsa_secp384r1_sha384)}; break;
                case crypto::x509::key_kind::p521: id.schemes = {uint16_t(SignatureScheme::ecdsa_secp521r1_sha512)}; break;
                case crypto::x509::key_kind::rsa: {
                    static constexpr SignatureScheme pss[] = {SignatureScheme::rsa_pss_rsae_sha256, SignatureScheme::rsa_pss_rsae_sha384,
                                                              SignatureScheme::rsa_pss_rsae_sha512};
                    static constexpr size_t digest[] = {32, 48, 64};
                    const size_t bits = pub.rsa().bits();
                    for (size_t i = 0; i < 3; ++i) {
                        if (rsa_pss_fits(bits, digest[i])) {
                            id.schemes.push_back(uint16_t(pss[i]));
                        }
                    }
                    break;
                }
                default: break;   // from_key took the key: its public half is the leaf's, of a kind above
            }
        }

        // The identity of a chain and a key on a token: the schemes of the
        // key's kind
        ServerIdentity token_identity_of(const std::vector<std::vector<byte>>& chain, const crypto::pkcs11::private_key& key) noexcept {
            ServerIdentity id = identity_of_chain(chain);
            schemes_of(id, key.public_key());
            id.key = &key;
            id.sign = token_sign;
            return id;
        }

        void identities_of(const vector<tls::identity>& ids, vector<ServerIdentity>& out, vector<tracked_ptr<const void>>& keep) noexcept {
            for (const auto& id : ids) {
                const IdentityState& st = IdentityAccess::state(id);
                std::vector<std::vector<byte>> chain;
                for (const auto& cert : st.certificates) {
                    auto der = cert.raw();
                    chain.emplace_back(der.data(), der.data() + der.size());
                }
                // the key's kind read under a use; the signatures, each a
                // use of its own (identity_sign). An identity closed by now
                // offers the schemes of its leaf's public key and signs
                // nothing: its handshakes end with io::errc::closed
                const crypto::detail::KeyUse<const IdentityState> use(st);
                if (!use) {
                    ServerIdentity closed = identity_of_chain(chain);
                    if (!st.certificates.empty()) {
                        schemes_of(closed, st.certificates[0].public_key());
                    }
                    closed.staple = &st.staple;
                    closed.owner = &st;
                    out.push_back(std::move(closed));
                    keep.push_back(IdentityAccess::word(id));
                    continue;
                }
                const IdentityKey& k = *st.key;
                if (st.token) {
                    // rules-lint: ok no secret: out takes ServerIdentity records (the chain's DER, the schemes, a pointer to the key in the
                    // identity's state); the private key stays in IdentityState::key, zeroed by identity::close()
                    out.push_back(token_identity_of(chain, *st.token));
                } else if (k.ed25519) {
                    out.push_back(identity_of(chain, *k.ed25519));
                } else if (k.ed448) {
                    out.push_back(identity_of(chain, *k.ed448));
                } else if (k.p256) {
                    out.push_back(identity_of(chain, *k.p256));
                } else if (k.p384) {
                    out.push_back(identity_of(chain, *k.p384));
                } else if (k.p521) {
                    out.push_back(identity_of(chain, *k.p521));
                } else {
                    out.push_back(identity_of(chain, *k.rsa));
                }
                out.back().staple = &st.staple;
                out.back().owner = &st;
                keep.push_back(IdentityAccess::word(id));
            }
        }

        IdentitySign identity_sign(const ServerIdentity& id, uint16_t scheme, const Bytes& content, Builder& out) {
            if (!id.owner) {
                return id.sign && id.sign(id.key, scheme, content, out) ? IdentitySign::made : IdentitySign::failed;
            }
            const crypto::detail::KeyUse<const IdentityState> use(*id.owner);
            if (!use || !id.sign) {
                return IdentitySign::closed;
            }
            return id.sign(id.key, scheme, content, out) ? IdentitySign::made : IdentitySign::failed;
        }

        EchSetup ech_setup(const EchServerKey& k, span<const byte> enc, const crypto::hpke::suite& suite, span<const byte> info,
                           optional<crypto::hpke::recipient>& out) noexcept {
            optional<crypto::detail::KeyUse<const EchKeyState>> use;
            if (k.owner) {
                use.emplace(*k.owner);
                if (!*use) {
                    return EchSetup::closed;
                }
            }
            auto r = crypto::hpke::recipient::setup(enc, *k.key, suite, info);
            if (!r) {
                return EchSetup::failed;
            }
            out.emplace(std::move(*r));
            return EchSetup::made;
        }

        RevocationConfig revocation_config(const config& c) noexcept {
            RevocationConfig r;
            r.revocation = c.revocation;
            r.revocation_timeout = c.revocation_timeout;
            r.crls = c.crls;
            r.fetch_crls = c.fetch_crls;
            r.revocation_cache = c.revocation_cache;
            return r;
        }

        expected<void, io::error> apply_revocation(TlsImpl& impl, const RevocationOutcome& o) noexcept {
            if (!o.ok) {
                impl.abort(o.alert);
                return unexpected(certificate_error(o.reason, "handshake", impl.describe()));
            }
            impl.set_revocation(o.status, uint8_t(o.source));
            return {};
        }

        bool client_checks_revocation(const config& c, const TlsImpl& impl) noexcept {
            return c.revocation != revocation_mode::off && !impl.result().resumed && !impl.result().verified_chain.empty();
        }

        void append_roots(std::string& t, const optional<crypto::x509::certificate_pool>& roots) noexcept {
            if (!roots) {
                sgcl::detail::append_key_part(t, "system");
                return;
            }
            const auto& sums = crypto::x509::detail::PoolAccess::data(*roots).sums;
            std::vector<std::string_view> sorted(sums.begin(), sums.end());
            std::sort(sorted.begin(), sorted.end());
            crypto::sha256 h;
            for (std::string_view d : sorted) {
                h.update(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size()));
            }
            const auto digest = h.digest();
            sgcl::detail::append_key_part(t, std::string_view(reinterpret_cast<const char*>(digest.data()), digest.size()));
        }

        std::string trust_of(const config& c) noexcept {
            std::string t;
            sgcl::detail::append_key_part(t, c.insecure_skip_verify ? "insecure" : "verify");
            // a session verified by DANE is resumed only under the same records (and one verified without, never under DANE)
            for (const auto& d : c.dane) {
                const char head[3] = {char(d.usage), char(d.selector), char(d.matching)};
                sgcl::detail::append_key_part(t, std::string_view(head, 3));
                sgcl::detail::append_key_part(t, std::string_view(reinterpret_cast<const char*>(d.data.data()), d.data.size()));
            }
            const char mode = char('0' + uint8_t(c.revocation));
            sgcl::detail::append_key_part(t, std::string_view(&mode, 1));
            append_roots(t, c.roots);
            for (const auto& id : c.identities) {
                const IdentityState& st = IdentityAccess::state(id);
                if (st.certificates.empty()) {
                    sgcl::detail::append_key_part(t, std::string_view());
                    continue;
                }
                const auto digest = crypto::sha256::of(st.certificates[0].raw());
                sgcl::detail::append_key_part(t, std::string_view(reinterpret_cast<const char*>(digest.data()), digest.size()));
            }
            return t;
        }

        ClientSetup client_setup(const config& c, const net::connection& transport) noexcept {
            ClientSetup s;
            s.settings = client_settings(c);
            identities_of(c.identities, s.settings.identities, s.keep);
            if (c.session_cache && c.ech_config_list.empty()) {
                s.cache = SessionCacheAccess::state(*c.session_cache);
                s.key = session_key(c.server_name, transport.remote_endpoint().port(), c.alpn, trust_of(c));
                s.settings.session = s.cache->take(s.key, time::now().unix_milli());
                s.settings.resumption = true;
                s.settings.tickets12 = c.session_tickets;
            }
            return s;
        }

        optional<io::error> check_client(const config& c) noexcept {
            if (c.ciphers.empty() || c.groups.empty()) {
                return config_error("a config without cipher suites or groups");
            }
            if (!valid(c.min_version) || !valid(c.max_version) || c.min_version > c.max_version) {
                return config_error("a config whose min_version and max_version are no range of TLS 1.2 and 1.3");
            }
            const ClientSettings s = client_settings(c);
            if (!s.tls13 && !s.tls12) {
                return config_error("a config with no version of min_version to max_version that has a cipher suite of its list");
            }
            if (!s.tls13) {
                bool curve = false;
                for (auto g : c.groups) {
                    curve |= g == group::x25519 || g == group::x448 || g == group::secp256r1 || g == group::secp384r1 || g == group::secp521r1;
                }
                if (!curve) {
                    return config_error("a config of TLS 1.2 alone without a group of it (X25519, X448, P-256, P-384, P-521)");
                }
            }
            if (c.server_name.empty() && !c.insecure_skip_verify) {
                return config_error("a config without a server name to verify");
            }
            // a host name of DNS is at most 253 bytes, a trailing dot apart
            // (RFC 1035 §2.3.4; the server_name extension's at most 255)
            if (c.server_name.size() - (c.server_name.as_string_view().ends_with('.') ? 1 : 0) > 253) {
                return config_error("a server name over 253 bytes");
            }
            if (!c.ech_config_list.empty()) {
                if (!s.tls13) {
                    return config_error("an ECH config list with a config that does not offer TLS 1.3");
                }
                if (!s.ech) {
                    // the list's own fault, as identity::from_pem reports a PEM's
                    const bool reads = bool(read_ech_configs(bytes_of(c.ech_config_list.data(), c.ech_config_list.size())));
                    return io::error(reads ? crypto::errc::unsupported : crypto::errc::malformed, "tls",
                                     string(reads ? "an ECH config list with no config of a KEM, a suite and a public name the module takes"
                                                  : "an ECH config list that does not read"));
                }
            }
            if (uint8_t(c.revocation) > uint8_t(revocation_mode::hard_fail)) {
                return config_error("a revocation of no value of its enumeration");
            }
            for (auto& p : c.alpn) {
                if (p.empty() || p.size() > 255) {
                    return config_error("an ALPN protocol of 0 or more than 255 bytes");
                }
            }
            return nullopt;
        }

        io::error ech_rejection(const io::error& e, const std::vector<byte>& retry) {
            if (retry.empty() || e.code() != make_error_code(alert::ech_required)) {
                return e;
            }
            string b64 = encoding::base64::standard.encode(bytes_of(retry.data(), retry.size()));
            return io::error(e.code(), e.op(), e.path() + string(EchRetryMarker) + b64, e.count());
        }

        expected<net::connection, io::error> block_client(const net::connection& transport, const config& given, time_point deadline) {
            if (auto e = check_client(given)) {
                return unexpected(*e);
            }
            optional<config> looked;
            if (wants_dns_ech(given)) {
                looked = given;
                looked->ech_config_list = co_ech_from_dns(given.server_name, transport.remote_endpoint().port(), given.ech_dns, deadline).wait();
            }
            const config& c = looked ? *looked : given;
            auto setup = client_setup(c, transport);
            auto impl = make_tracked<TlsImpl>(transport, setup.settings, setup.keep, setup.cache, setup.key);
            if (c.revocation != revocation_mode::off) {
                impl->hold_sessions12();
            }
            auto r = impl->handshake(deadline);
            if (!r) {
                impl->drop_held_session();
                (void)transport.close();
                io::error e = impl->result().ech_rejected ? ech_rejection(r.error(), impl->result().ech_retry_configs) : r.error();
                impl->let_go_result_bytes();   // the retry configs are in the error now (DESIGN 1413)
                return unexpected(std::move(e));
            }
            if (client_checks_revocation(c, *impl)) {
                auto o = co_check_revocation(revocation_check(c, impl->result().verified_chain, impl->result().ocsp_staple, deadline)).wait();
                impl->let_go_result_bytes();   // the staple read: nothing reads it after the check (DESIGN 1413)
                if (auto a = apply_revocation(*impl, o); !a) {
                    impl->drop_held_session();
                    return unexpected(a.error());
                }
            }
            impl->let_go_result_bytes();
            impl->release_held_session();
            return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(std::move(impl)));
        }

        async::task<expected<net::connection, io::error>> co_client(net::connection transport, config c, time_point deadline) noexcept {
            if (auto e = check_client(c)) {
                co_return unexpected(*e);
            }
            if (wants_dns_ech(c)) {
                c.ech_config_list = co_await co_ech_from_dns(c.server_name, transport.remote_endpoint().port(), c.ech_dns, deadline);
            }
            // rules-lint: ok the program's configuration, held for the call it awaits
            auto setup = client_setup(c, transport);
            auto impl = make_tracked<TlsImpl>(transport, setup.settings, setup.keep, setup.cache, setup.key);
            if (c.revocation != revocation_mode::off) {
                impl->hold_sessions12();
            }
            auto r = co_await impl->async_handshake(deadline);
            if (!r) {
                impl->drop_held_session();
                (void)transport.close();
                io::error e = impl->result().ech_rejected ? ech_rejection(r.error(), impl->result().ech_retry_configs) : r.error();
                impl->let_go_result_bytes();   // the retry configs are in the error now (DESIGN 1413)
                co_return unexpected(std::move(e));
            }
            if (client_checks_revocation(c, *impl)) {
                auto o = co_await co_check_revocation(revocation_check(c, impl->result().verified_chain, impl->result().ocsp_staple, deadline));
                impl->let_go_result_bytes();   // the staple read: nothing reads it after the check (DESIGN 1413)
                if (auto a = apply_revocation(*impl, o); !a) {
                    impl->drop_held_session();
                    co_return unexpected(a.error());
                }
            }
            impl->let_go_result_bytes();
            impl->release_held_session();
            co_return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(std::move(impl)));
        }

        async::task<void> co_refresh_staple(tls::identity id) noexcept {
            const IdentityState& st = IdentityAccess::state(id);
            StapleHolder& holder = IdentityAccess::staple(id);
            auto f = co_await co_fetch_staple(st.certificates[0], st.certificates[1], sgcl::clock::now() + 10 * second);
            if (f) {
                holder.set(std::vector<byte>(f->der.data(), f->der.data() + f->der.size()), f->this_update, f->next_update);
            }
            std::lock_guard<std::mutex> g(holder.lock);
            holder.fetching = false;
            if (!f) {
                holder.retry_at = time::now().unix_seconds() + 60;
            }
        }

        void refresh_staples(const vector<tls::identity>& ids) noexcept {
            const int64_t now = time::now().unix_seconds();
            for (const auto& id : ids) {
                const IdentityState& st = IdentityAccess::state(id);
                if (st.certificates.size() < 2 || st.certificates[0].ocsp_servers().empty()) {
                    continue;
                }
                StapleHolder& holder = IdentityAccess::staple(id);
                {
                    std::lock_guard<std::mutex> g(holder.lock);
                    if (holder.fetching || now < holder.refresh_at || now < holder.retry_at) {
                        continue;
                    }
                    holder.fetching = true;
                }
                async::detail::QuietWakes quiet;   // noexcept: where the workers cannot start, the fetch is queued for their next start (DESIGN 1130)
                async::go(co_refresh_staple(id));
            }
        }

        bool server_checks_revocation(const RevocationConfig& c, const TlsImpl& impl) noexcept {
            return c.revocation != revocation_mode::off && !impl.server_result().resumed && !impl.server_result().verified_chain.empty();
        }

        async::task<expected<SelectedIdentities, io::error>> co_select(identity_function f, function<void(const string&)> on_error, HelloInfo info,
                                                                       tracked_ptr<SelectionClaim> claim) noexcept {
            client_hello hello;
            hello.server_name = std::move(info.server_name);
            hello.alpn = std::move(info.alpn);
            // The identity's use by this handshake taken (DESIGN 1145): one
            // its manager (acme) replaced and closed between giving it and
            // here is asked for again; each such answer needs a replacement
            // of its own, so a few attempts are plenty. A handshake that
            // ended at its deadline meanwhile (DESIGN 1244) is asked for
            // nothing more: this frame holds nothing of it but the claim
            expected<SelectedIdentities, io::error> result = unexpected(config_error("an identity_for whose identities were closed by their manager as it gave them"));
            for (int attempt = 0; attempt < 4 && claim->state.load(std::memory_order_acquire) == SelectionClaim::Open; ++attempt) {
                expected<tls::identity, io::error> id = unexpected(config_error("an identity_for that threw"));
                try {
                    id = co_await f(hello);
                } catch (...) {
                    // the handshake ends as for no identity; the exception
                    // told to on_error (DESIGN 1244), the listener going on
                    net::detail::tell_error(on_error, "tls", net::detail::thrown_text("identity_for", std::current_exception()));
                }
                if (!id) {
                    result = unexpected(id.error());
                    break;
                }
                SelectedIdentities out;
                out.counted = IdentityAccess::word(*id);
                if (out.counted && !begin_identity_use(IdentityAccess::state(*id))) {
                    continue;
                }
                identities_of(vector<tls::identity>{*id}, out.identities, out.keep);
                claim->counted = out.counted;   // the handshake's to give back if it finds this answer delivered as its deadline passed
                result = std::move(out);
                break;
            }
            // Every end of the choice, an answer or a failure, claims once
            // (DESIGN 1244, round 1): delivered, the handshake takes the
            // result; abandoned, the handshake has ended (or, outside a
            // listener, waits for this end), and the choice gives back the
            // use it took and the listener's places it holds
            int open = SelectionClaim::Open;
            if (claim->state.compare_exchange_strong(open, SelectionClaim::Delivered, std::memory_order_acq_rel)) {
                co_return result;
            }
            if (result && result->counted) {
                end_identity_use(result->counted);
            }
            if (claim->place) {
                claim->place->leave();
            }
            if (claim->ended) {
                claim->ended->set();   // the handshake outside a listener, waiting for this end (round 2)
            }
            co_return unexpected(io::error(std::make_error_code(std::errc::timed_out), "handshake", "identity_for answered after identity_for_timeout"));
        }

        bool begin_identity_use(const IdentityState& st) noexcept {
            uint64_t v = st.handshakes.load(std::memory_order_acquire);
            for (;;) {
                if ((v & (IdentityState::Retired | IdentityState::Handed)) == IdentityState::Retired && (v & IdentityState::Count) == 0) {
                    return false;   // closed by its retirement
                }
                if (st.handshakes.compare_exchange_weak(v, v + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return true;
                }
            }
        }

        void end_identity_use(const IdentityState& st) noexcept {
            const uint64_t was = st.handshakes.fetch_sub(1, std::memory_order_acq_rel);
            if ((was & (IdentityState::Retired | IdentityState::Handed)) == IdentityState::Retired && (was & IdentityState::Count) == 1) {
                crypto::detail::close_keys(st);   // the last use of a replaced identity
            }
        }

        void end_identity_use(const tracked_ptr<const void>& state) noexcept {
            end_identity_use(*static_cast<const IdentityState*>(state.get()));
        }

        void hand_out_identity(const tls::identity& id) noexcept {
            if (IdentityAccess::word(id)) {
                IdentityAccess::state(id).handshakes.fetch_or(IdentityState::Handed, std::memory_order_acq_rel);
            }
        }

        void retire_identity(const tls::identity& id) noexcept {
            if (!IdentityAccess::word(id)) {
                return;
            }
            const IdentityState& st = IdentityAccess::state(id);
            const uint64_t was = st.handshakes.fetch_or(IdentityState::Retired, std::memory_order_acq_rel);
            if ((was & (IdentityState::Retired | IdentityState::Handed)) == 0 && (was & IdentityState::Count) == 0) {
                crypto::detail::close_keys(st);   // no handshake uses it
            }
        }

        ServerSetup server_setup(const config& c) noexcept {
            ServerSetup s;
            s.settings.ciphers.clear();
            bool has12 = false;
            for (auto x : c.ciphers) {
                s.settings.ciphers.push_back(uint16_t(x));
                has12 |= known12(Cipher(x));
            }
            // TLS 1.2 taken as the client offers it: min_version 1.2 and a
            // suite of 1.2 in the list (a server's max_version is 1.3)
            s.settings.tls12 = has12 && c.min_version <= version::tls12;
            s.settings.groups.clear();
            for (auto g : c.groups) {
                s.settings.groups.push_back(uint16_t(g));
            }
            s.settings.alpn = c.alpn;
            identities_of(c.identities, s.settings.identities, s.keep);
            if (c.identity_for) {
                const duration bound = c.identity_for_timeout ? *c.identity_for_timeout : c.handshake_timeout;   // the choice's own (DESIGN 1244, round 1)
                s.select = make_tracked<IdentitySelector>([f = c.identity_for, e = c.on_error, bound](HelloInfo info, tracked_ptr<SelectionClaim> claim) {
                    claim->on_error = e;   // the handshake's, should the choice's bound pass first
                    claim->bound = bound;
                    return co_select(f, e, std::move(info), claim);
                });
            }
            s.settings.client_auth = uint8_t(c.client_auth);
            s.settings.client_roots = c.client_roots;
            // what a ticket is made under, which the ticket carries: a copy
            // of the config of another trust (its client_roots, client_auth
            // or revocation), which shares the ticket keys, resumes none of
            // its tickets — a resumed handshake checks no client certificate
            {
                std::string t;
                append_roots(t, c.client_roots);
                const char modes[2] = {char('0' + uint8_t(c.client_auth)), char('0' + uint8_t(c.revocation))};
                sgcl::detail::append_key_part(t, std::string_view(modes, 2));
                const auto digest = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size()));
                std::memcpy(s.settings.trust, digest.data(), sizeof s.settings.trust);
            }
            s.settings.key_log = key_log_sink(c);
            if (c.session_tickets) {
                s.settings.tickets = &TicketKeysAccess::keys(c.ticket_keys);
                s.settings.ticket_lifetime = uint32_t(c.ticket_lifetime.seconds());
                s.keep.push_back(TicketKeysAccess::word(c.ticket_keys));
            }
            if (c.revocation != revocation_mode::off) {
                s.revocation = revocation_config(c);
            }
            if (c.ocsp_stapling) {
                s.stapled = c.identities;
            }
            for (const auto& k : c.ech_keys) {
                const auto& st = EchKeyAccess::state(k);
                EchServerKey e;
                e.config = st.config.raw;
                e.id = st.config.id;
                e.kem = st.config.kem;
                e.suites = st.config.suites;
                {
                    // the pointer taken under a use (close() resets it); read
                    // only under a use of the owner (ech_setup), never once closed
                    const crypto::detail::KeyUse<const EchKeyState> use(st);
                    e.key = use ? st.key.get() : nullptr;
                }
                e.owner = &st;
                s.settings.ech_keys.push_back(std::move(e));
                s.keep.push_back(EchKeyAccess::word(k));
            }
            if (!c.ech_keys.empty()) {
                s.settings.ech_retry_configs = ech_list_of(c.ech_keys, true);
            }
            return s;
        }

        // rules-lint: ok the program's configuration, held for the call it awaits
        async::task<expected<net::connection, io::error>> co_server(net::connection transport, ServerSetup setup, time_point deadline,
                                                                    tracked_ptr<HandshakePlace> place) noexcept {
            refresh_staples(setup.stapled);
            auto impl = make_tracked<TlsImpl>(transport, setup.settings, setup.keep, setup.select);
            let_go_plain(setup.settings);   // the machine has its own copy: the frame's chains not held across the handshake (DESIGN 1423)
            impl->set_place(place);
            auto r = co_await impl->async_handshake(deadline);
            if (!r) {
                (void)transport.close();
                co_return unexpected(r.error());
            }
            if (server_checks_revocation(setup.revocation, *impl)) {
                auto o = co_await co_check_revocation(revocation_check(setup.revocation, impl->server_result().verified_chain, std::vector<byte>(), impl->handshake_deadline()));
                if (auto a = apply_revocation(*impl, o); !a) {
                    co_return unexpected(a.error());
                }
            }
            co_return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(std::move(impl)));
        }

        expected<net::listener, io::error> make_listener(const net::listener& inner, const config& c) {
            tracked_ptr<TlsListenerImpl> impl = make_tracked<TlsListenerImpl>(inner, server_setup(c), c.handshake_timeout, c.max_handshakes, c.max_handshakes_per_address);
            if (c.ocsp_stapling) {
                refresh_staples(c.identities);   // fetched now, for the first connections
            }
            TlsListenerImpl::start(impl);
            return net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(std::move(impl)));
        }
    }

    expected<net::connection, io::error> server(const net::connection& transport, const config& c) {
        io::detail::check_empty(transport);   // an empty transport: the logic_error at the call (DESIGN 782)
        if (auto e = detail::check_server(c)) {
            return unexpected(*e);
        }
        auto setup = detail::server_setup(c);
        detail::refresh_staples(setup.stapled);
        const time_point deadline = sgcl::clock::now() + c.handshake_timeout;
        auto impl = make_tracked<detail::TlsImpl>(transport, setup.settings, setup.keep, setup.select);
        auto r = impl->handshake(deadline);
        if (!r) {
            (void)transport.close();
            return unexpected(r.error());
        }
        if (detail::server_checks_revocation(setup.revocation, *impl)) {
            auto o = detail::co_check_revocation(detail::revocation_check(setup.revocation, impl->server_result().verified_chain, std::vector<byte>(), impl->handshake_deadline())).wait();
            if (auto a = detail::apply_revocation(*impl, o); !a) {
                return unexpected(a.error());
            }
        }
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(std::move(impl)));
    }

    expected<crypto::secret_bytes, io::error> export_keying_material(const net::connection& c, string_view label, span<const byte> context, size_t length) {
        const detail::TlsImpl* t = c ? dynamic_cast<const detail::TlsImpl*>(&net::detail::ConnectionAccess::impl(c)) : nullptr;
        // the one rule of both exporters (export_arguments), with the largest
        // hash before the result is allocated; the suite's own in the engine
        if (!t || !detail::export_arguments(label, context.size(), length, detail::MaxHashSize)) {
            return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "tls export", string(label)));
        }
        crypto::secret_bytes out(length);   // plain memory zeroed when it goes, never a managed vector (RULES 3.17)
        const detail::ExportAnswer a = t->export_keying_material(label, context, out);
        if (a == detail::ExportAnswer::done) {
            return out;
        }
        if (a == detail::ExportAnswer::unavailable && t->export_ended()) {   // closed or failed: the exporter's secret zeroed with the end of its work
            return unexpected(net::detail::closed_error("tls export", string(label)));
        }
        return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "tls export", string(label)));
    }

    namespace detail {
        vector<byte> server_leaf_der(const net::connection& c) {
            const TlsImpl* t = c ? dynamic_cast<const TlsImpl*>(&net::detail::ConnectionAccess::impl(c)) : nullptr;
            vector<byte> out;
            if (!t) {
                return out;
            }
            if (t->is_server()) {
                if (auto* d = t->local_leaf()) {
                    out = vector<byte>(d->begin(), d->end());
                }
                return out;
            }
            const auto& chain = t->result().peer_certificates;
            if (!chain.empty()) {
                auto raw = chain[0].raw();
                out = vector<byte>(raw.begin(), raw.end());
            }
            return out;
        }
    }

    optional<state> state_of(const net::connection& c) noexcept {
        if (!c) {
            return nullopt;
        }
        auto* t = dynamic_cast<const detail::TlsImpl*>(&net::detail::ConnectionAccess::impl(c));
        if (!t) {
            return nullopt;
        }
        state s;
        if (t->is_server()) {
            const auto& r = t->server_result();
            s.version = tls::version(r.version);
            s.cipher = tls::cipher(uint16_t(r.cipher));
            s.group = tls::group(uint16_t(r.group));
            s.server_name = r.server_name;
            s.alpn = r.alpn;
            s.peer_certificates = r.peer_certificates;
            s.resumed = r.resumed;
            s.revocation = t->revocation();
            s.revocation_source = tls::revocation_source(t->revocation_source());
            s.ech_accepted = r.ech_accepted;
            return s;
        }
        const auto& r = t->result();
        s.version = tls::version(r.version);
        s.cipher = tls::cipher(uint16_t(r.cipher));
        s.group = tls::group(uint16_t(r.group));
        s.server_name = r.server_name;
        s.alpn = r.alpn;
        s.peer_certificates = r.peer_certificates;
        s.resumed = r.resumed;
        s.revocation = t->revocation();
        s.revocation_source = tls::revocation_source(t->revocation_source());
        s.ech_accepted = r.ech_accepted;
        s.dane = r.dane;
        return s;
    }
}

namespace sgcl::inline v1::net::tls {
    expected<identity, io::error> identity::from_pkcs12(const slice<const byte>& file, span<const byte> password) noexcept {
        auto p = crypto::pkcs12::parse(file, password);
        if (!p) {
            return unexpected(io::error(p.error().code(), "identity", p.error().message()));
        }
        // the file is this call's own: its key zeroed when the call ends,
        // whatever it answers (an identity made holds a key of its own),
        // never left to the sweep of the file's state (RULES 3.17; DESIGN
        // 1082 B)
        auto r = from_pkcs12(*p);
        p->close();
        return r;
    }

    vector<byte> ech_config_list(const vector<ech_key>& keys) {
        auto l = detail::ech_list_of(keys, false);
        return vector<byte>(l.data(), l.data() + l.size());
    }

    vector<byte> ech_retry_configs(const io::error& e) noexcept {
        if (e.code() != make_error_code(alert::ech_required)) {
            return {};
        }
        const std::string_view p = e.path().as_string_view();
        const size_t at = p.rfind(detail::EchRetryMarker);
        if (at == std::string_view::npos) {
            return {};
        }
        auto b = encoding::base64::standard.decode(string(p.substr(at + detail::EchRetryMarker.size())));
        return b ? *b : vector<byte>();
    }

    namespace detail {
        KeyLog key_log_sink(const config& c) {
            if (!c.key_log) {
                return KeyLog();
            }
            // the line a view of log_key's buffer, zeroed when this returns:
            // the library keeps no copy; the writer holds what it chooses to
            return [w = *c.key_log](span<const byte> line) {
                std::lock_guard<std::mutex> g(key_log_lock);
                (void)w.write(line);
            };
        }

        ClientSettings client_settings(const config& c) noexcept {
            ClientSettings s;
            s.server_name = c.server_name;
            s.roots = c.roots;
            s.insecure_skip_verify = c.insecure_skip_verify;
            s.dane = c.dane;
            // the versions offered: those of min_version..max_version with
            // a suite of their own in the list; the suites of those
            bool has13 = false, has12 = false;
            for (auto x : c.ciphers) {
                has13 |= known(Cipher(x));
                has12 |= known12(Cipher(x));
            }
            s.tls13 = has13 && c.max_version >= version::tls13 && c.min_version <= version::tls13;
            s.tls12 = has12 && c.min_version <= version::tls12;
            s.ciphers.clear();
            for (auto x : c.ciphers) {
                if ((s.tls13 && known(Cipher(x))) || (s.tls12 && known12(Cipher(x)))) {
                    s.ciphers.push_back(uint16_t(x));
                }
            }
            s.groups.clear();
            s.key_shares.clear();
            bool x25519 = false;
            for (auto g : c.groups) {
                s.groups.push_back(uint16_t(g));
                x25519 |= g == group::x25519;
            }
            if (!c.groups.empty()) {
                s.key_shares.push_back(uint16_t(c.groups[0]));
                if (c.groups[0] == group::x25519_mlkem768 && x25519) {
                    s.key_shares.push_back(uint16_t(group::x25519));
                }
            }
            s.alpn = c.alpn;
            s.status_request = c.revocation != revocation_mode::off && !c.insecure_skip_verify;
            if (!c.ech_config_list.empty()) {
                // ECH (RFC 9849): the first config the module can use, TLS 1.3 alone
                s.ech = choose_ech(bytes_of(c.ech_config_list.data(), c.ech_config_list.size()));
                s.tls12 = false;
                if (s.tls13) {
                    s.ciphers.clear();
                    for (auto x : c.ciphers) {
                        if (known(Cipher(x))) {
                            s.ciphers.push_back(uint16_t(x));
                        }
                    }
                }
            }
            s.key_log = key_log_sink(c);
            return s;
        }

        vector<byte> ech_of_records(const expected<vector<net::dns::svcb>, io::error>& found) noexcept {
            if (!found) {
                return {};
            }
            for (const auto& r : *found) {
                if (r.priority == 0 || r.ech.empty()) {
                    continue;
                }
                bool known = true;
                for (uint16_t k : r.mandatory) {
                    known &= k >= 1 && k <= 7;
                }
                if (known && choose_ech(bytes_of(r.ech.data(), r.ech.size()))) {
                    return r.ech;
                }
            }
            return {};
        }

        string ech_query_name(const string& server_name, uint16_t port) noexcept {
            std::string q;
            if (port != 443) {
                q = "_" + std::to_string(port) + "._https.";
            }
            q += server_name.as_string_view();
            if (q.back() != '.') {
                q += '.';
            }
            return string(std::string_view(q));
        }

        async::task<vector<byte>> co_ech_from_dns(string server_name, uint16_t port, net::dns::options o, time_point deadline) noexcept {
            async::stop_source bound;
            const auto left = deadline - sgcl::clock::now();
            bound.stop_after(left > decltype(left)::zero() ? duration(left / 2) : duration());
            auto found = co_await net::dns::async_lookup_https(ech_query_name(server_name, port), o, bound.token());
            co_return ech_of_records(found);
        }

        async::task<expected<net::connection, io::error>> co_connect(string address, config c) noexcept {
            auto cfg = for_address(address, c);
            if (!cfg) {
                co_return unexpected(cfg.error());
            }
            const time_point deadline = sgcl::clock::now() + c.handshake_timeout;
            // ECH from DNS: the HTTPS record asked beside the TCP connect
            async::task<vector<byte>> ech;
            const bool dns_ech = wants_dns_ech(*cfg);
            if (dns_ech) {
                auto target = net::detail::parse_target(address, "dial tls");
                ech = async::spawn(co_ech_from_dns(cfg->server_name, target ? target->port : uint16_t(443), cfg->ech_dns, deadline));
            }
            auto t = co_await net::tcp::async_connect(address, c.handshake_timeout);
            if (!t) {
                co_return unexpected(t.error());   // the lookup, dropped, ends at its own bound
            }
            if (dns_ech) {
                cfg->ech_config_list = co_await ech;
                cfg->ech_from_dns = false;   // asked once: co_client does not ask again
            }
            auto r = co_await co_client(*t, *cfg, deadline);
            vector<byte> retry = r ? vector<byte>() : ech_retry_configs(r.error());
            if (r || retry.empty()) {
                co_return r;
            }
            // ECH rejected with retry_configs from a server authenticated for
            // the public name: once more with them (RFC 9849 §6.1.6)
            cfg->ech_config_list = retry;
            auto again = co_await net::tcp::async_connect(address, c.handshake_timeout);
            if (!again) {
                co_return unexpected(again.error());
            }
            co_return co_await co_client(*again, *cfg, deadline);
        }

        optional<io::error> check_server(const config& c) noexcept {
            bool has13 = false;
            for (auto x : c.ciphers) {
                has13 |= known(Cipher(x));
            }
            if (!has13 || c.groups.empty()) {
                return config_error("a server's config without TLS 1.3 cipher suites or groups");
            }
            if (!valid(c.min_version) || !valid(c.max_version) || c.min_version > c.max_version || c.max_version != version::tls13) {
                return config_error("a server's config without TLS 1.3 in min_version to max_version (a server takes 1.3, and 1.2 beside it)");
            }
            if (c.identities.empty() && !c.identity_for) {
                return config_error("a server's config without an identity or an identity_for");
            }
            if (c.session_tickets && (c.ticket_lifetime < second || c.ticket_lifetime > 7 * 24 * hour)) {
                return config_error("a ticket lifetime under a second or past seven days");
            }
            if (c.client_auth != client_auth::none && c.client_auth != client_auth::request && c.client_auth != client_auth::require) {
                return config_error("a client_auth of no value of its enumeration");
            }
            if (uint8_t(c.revocation) > uint8_t(revocation_mode::hard_fail)) {
                return config_error("a revocation of no value of its enumeration");
            }
            for (auto& p : c.alpn) {
                if (p.empty() || p.size() > 255) {
                    return config_error("an ALPN protocol of 0 or more than 255 bytes");
                }
            }
            return nullopt;
        }
    }

    async::task<expected<net::listener, io::error>> async_listen(string address, config c) noexcept {
        if (auto e = detail::check_server(c)) {
            co_return unexpected(*e);
        }
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return unexpected(l.error());
        }
        co_return detail::make_listener(*l, c);
    }

    namespace {
        async::task<expected<net::connection, io::error>> co_async_server(net::connection transport, config c) noexcept {
            if (auto e = detail::check_server(c)) {
                co_return unexpected(*e);
            }
            co_return co_await detail::co_server(std::move(transport), detail::server_setup(c), sgcl::clock::now() + c.handshake_timeout);
        }
    }

    async::task<expected<net::connection, io::error>> async_server(net::connection transport, config c) {
        io::detail::check_empty(transport);   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        return co_async_server(std::move(transport), std::move(c));
    }
}

namespace sgcl::inline v1::net::tls {
    expected<net::connection, io::error> connect(const string& address, const config& c) {
        return detail::co_connect(address, c).wait();
    }

    async::task<expected<net::connection, io::error>> async_connect(string address, config c) noexcept {
        return detail::co_connect(std::move(address), std::move(c));
    }

    expected<net::connection, io::error> client(const net::connection& transport, const config& c) {
        io::detail::check_empty(transport);   // an empty transport: the logic_error at the call (DESIGN 782)
        return detail::block_client(transport, c, sgcl::clock::now() + c.handshake_timeout);
    }
}
