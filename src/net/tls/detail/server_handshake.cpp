//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/server_handshake.h (DESIGN 570: the compiled library; tools/move_bodies.py),
// and the server's TLS 1.2 (RFC 5246, RFC 7627, RFC 8422, RFC 5746, RFC 5077, RFC 7507; the restricted profile
// of NIST SP 800-52r2: the header's comment)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/time/datetime.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/key_share.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/prf.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls/detail/session.h>
#include <src/net/tls/detail/signature.h>
#include <src/net/tls/detail/types.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::tls::detail {
    ExportAnswer ServerHandshake::export_keying_material(string_view label, span<const byte> context, span<byte> out) const noexcept {
        if (!_exportable) {
            return ExportAnswer::unavailable;
        }
        return export_keying(_hash, _exporter, _exporter12 ? _randoms : nullptr, label, context, out);
    }

    auto ServerHandshake::local_leaf() const noexcept -> const std::vector<byte>* {
        if (_result.identity < _settings.identities.size() && !_settings.identities[_result.identity].chain.empty()) {
            return &_settings.identities[_result.identity].chain[0];
        }
        return nullptr;
    }

    // --- TLS 1.2 ------------------------------------------------------------------------

    namespace {
        // The curves of TLS 1.2's ECDHE (RFC 8422 §5.1.1; the hybrid
        // X25519MLKEM768 is 1.3's)
        constexpr bool curve12(uint16_t g) noexcept {
            return g == uint16_t(Group::x25519) || g == uint16_t(Group::x448) || g == uint16_t(Group::secp256r1) || g == uint16_t(Group::secp384r1) ||
                   g == uint16_t(Group::secp521r1);
        }

        // The named curve of an ECDSA key (0: none, an Ed25519, Ed448 or RSA key)
        constexpr uint16_t curve_of(crypto::x509::key_kind k) noexcept {
            using crypto::x509::key_kind;
            return k == key_kind::p256 ? uint16_t(Group::secp256r1) : k == key_kind::p384 ? uint16_t(Group::secp384r1) : k == key_kind::p521 ? uint16_t(Group::secp521r1) : 0;
        }

        // RSA's PKCS #1 v1.5 schemes, which 1.2 allows after PSS (RFC 8446
        // §4.2.3 for 1.2; SHA-1 never, RFC 9155); every key of the module
        // (1024 bits or more) holds SHA-512's DigestInfo
        constexpr uint16_t Pkcs1Schemes[] = {0x0401, 0x0501, 0x0601};

        // CertificateRequest's certificate types: rsa_sign, ecdsa_sign (an
        // Ed25519 key's too, RFC 8422 §5.5)
        constexpr uint8_t RequestTypes12[] = {1, 64};
    }

    const Step& ServerHandshake::change_cipher_spec() noexcept {
        _step.clear();
        if (_state == State::wait12_ccs || _state == State::wait12_resumed_ccs) {
            _push_install12(Action::Kind::install_read, _s->client_keys);
            _state = _state == State::wait12_ccs ? State::wait12_finished : State::wait12_resumed_finished;
            return _step;
        }
        if (_tls12 && _state != State::failed) {
            return _fail(_alert(AlertDescription::unexpected_message, "a change_cipher_spec out of order"));
        }
        return _step;   // TLS 1.3's compatibility record: nothing
    }

    bool ServerHandshake::_takes13() const noexcept {
        for (uint16_t c : _settings.ciphers) {
            if (known(Cipher(c))) {
                return true;
            }
        }
        return false;
    }

    expected<void, Alert> ServerHandshake::_client_hello12(const Bytes& message, const ClientHello& ch) {
        if (_settings.dtls && _settings.cookies.make) {
            // DTLS 1.2's cookie (RFC 6347 §4.2.1): a hello without one
            // answered by a HelloVerifyRequest, nothing kept; one with it
            // taken when the listener made it for this peer and this random;
            // an invalid one (not made for this peer and hello, or an old
            // one) answered as a hello without one, a fresh request (§4.2.1:
            // a client whose cookie went bad starts over); a valid one the
            // listener refuses (its caps, a copy of an old one) dropped
            uint8_t info[64];
            bool fresh = ch.cookie.empty();
            if (!fresh) {
                size_t info_size = 0;
                const CookieCheck k = _settings.cookies.check(_settings.cookies.context, reinterpret_cast<const uint8_t*>(ch.cookie.data()), ch.cookie.size(), info, info_size);
                if (k == CookieCheck::refused) {
                    return unexpected(_alert(AlertDescription::handshake_failure, "a cookie refused: past the listener's caps, or a copy of an old one"));
                }
                fresh = k != CookieCheck::taken || info_size != 33 || info[0] != 12 || std::memcmp(info + 1, ch.random.data(), 32) != 0;
            }
            if (fresh) {
                info[0] = 12;
                std::memcpy(info + 1, ch.random.data(), 32);
                uint8_t cookie[255];
                const size_t c = _settings.cookies.make(_settings.cookies.context, info, 33, cookie);
                if (c == 0) {
                    return unexpected(_alert(AlertDescription::internal_error, "no cookie made"));
                }
                auto& out = _step.out;
                const size_t at = out.size();
                Builder w(out);
                write_hello_verify_request(w, bytes_of(cookie, c));
                _push_send(Epoch::initial, at, out.size() - at);
                _stateless = true;
                return {};
            }
        }
        _tls12 = true;
        _result.version = Tls12;
        const Extensions& x = ch.extensions;
        // RFC 7507 §3: a client that fell back to 1.2 from a server that
        // takes 1.3 was downgraded by something between
        if (ch.cipher_suites.contains(FallbackScsv) && _takes13()) {
            return unexpected(_alert(AlertDescription::inappropriate_fallback, "TLS_FALLBACK_SCSV in a ClientHello of TLS 1.2 to a server of TLS 1.3 (RFC 7507)"));
        }
        if (!ch.null_compression_offered()) {
            return unexpected(Alert{AlertDescription::illegal_parameter, ch.compression_at, "compression methods without null (RFC 5246 §7.4.1.2)"});
        }
        // RFC 5746 §3.6: renegotiation_info empty in the first hello, or its SCSV
        _reneg12 = ch.cipher_suites.contains(EmptyRenegotiationScsv);
        if (auto ri = x.find(RenegotiationInfo)) {
            auto v = read_renegotiation_info(*ri);
            if (!v) {
                return unexpected(v.error());
            }
            if (!v->empty()) {
                return unexpected(_alert(AlertDescription::handshake_failure, "renegotiation_info of a renegotiation in the first ClientHello (RFC 5746 §3.6)"));
            }
            _reneg12 = true;
        }
        // RFC 7627 §5.2: a server may abort a handshake without the extended master secret
        auto ems = x.find(ExtensionType::extended_master_secret);
        if (!ems) {
            return unexpected(_alert(AlertDescription::handshake_failure, "a TLS 1.2 client without the extended master secret (RFC 7627)"));
        }
        if (auto e = read_empty(*ems); !e) {
            return unexpected(e.error());
        }
        if (auto pf = x.find(ExtensionType::ec_point_formats)) {
            auto f = read_point_formats(*pf);
            if (!f) {
                return unexpected(f.error());
            }
            bool uncompressed = false;
            for (auto b : *f) {
                uncompressed |= uint8_t(b) == 0;
            }
            if (!uncompressed) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "ec_point_formats without the uncompressed form (RFC 8422 §5.1.2)"));
            }
            _points12 = true;
        }
        // RFC 9155 §3: without signature_algorithms 1.2 defaults to SHA-1
        auto schemes_body = x.find(ExtensionType::signature_algorithms);
        if (!schemes_body) {
            return unexpected(_alert(AlertDescription::handshake_failure, "a TLS 1.2 client without signature_algorithms (SHA-1's default, RFC 9155)"));
        }
        auto schemes = read_signature_schemes(*schemes_body);
        if (!schemes) {
            return unexpected(schemes.error());
        }
        auto groups_body = x.find(ExtensionType::supported_groups);
        if (!groups_body) {
            return unexpected(_alert(AlertDescription::handshake_failure, "a TLS 1.2 client without supported_groups (no ECDHE without it)"));
        }
        auto groups = read_groups(*groups_body);
        if (!groups) {
            return unexpected(groups.error());
        }
        if (auto st = x.find(ExtensionType::status_request)) {
            auto ocsp = read_status_request(*st);
            if (!ocsp) {
                return unexpected(ocsp.error());
            }
            _status_requested = *ocsp;
        }
        if (ch.session_id.size()) {
            sgcl::detail::copy_bytes(_session_id, ch.session_id.data(), ch.session_id.size());
            _session_id_size = ch.session_id.size();
        }
        string sni;
        if (auto sn = x.find(ExtensionType::server_name)) {
            auto host = read_server_name(*sn);
            if (!host) {
                return unexpected(host.error());
            }
            sni = string(std::string_view(reinterpret_cast<const char*>(host->data()), host->size()));
        }
        _result.server_name = sni;
        if (auto p = _choose_alpn(x); !p) {
            return p;
        }
        _ticket12 = _settings.tickets && x.find(SessionTicket);
        if (auto u = x.find(ExtensionType::use_srtp); u && !_settings.srtp_profiles.empty()) {
            if (auto t = _choose_srtp(*u); !t) {
                return t;
            }
        }
        auto resumed = _try_ticket12(ch, sni);
        if (!resumed) {
            return unexpected(resumed.error());
        }
        if (*resumed) {
            _s->transcript.emplace(_hash);
            _add12(message);
            _resumed_flight12();
            return {};
        }
        if (auto c = _choose12(ch, sni, *schemes, *groups); !c) {
            return c;
        }
        _hash = hash_of(_result.cipher);
        _s->transcript.emplace(_hash);
        _keep12 = _settings.client_auth != 0;   // a client's CertificateVerify signs every message before it
        _add12(message);
        return _server_flight12();
    }

    // A ticket of the client's SessionTicket (RFC 5077 §3.4) taken: one of
    // the 1.2 content that opens under the keys, with a session id beside it
    // (whose echo tells the client), of a suite the client offers and the
    // settings take, made under the same trust, within its lifetime, for the
    // same name (RFC 6066 §3), of a curve of 1.2, with a client chain where
    // one is required, its leaf within its time. Anything else is no error:
    // a full handshake
    expected<bool, Alert> ServerHandshake::_try_ticket12(const ClientHello& ch, const string& sni) {
        auto body = ch.extensions.find(SessionTicket);
        if (!_settings.tickets || !body || body->size() < TicketKeys::Overhead || body->size() > MaxTicket || ch.session_id.empty()) {
            return false;
        }
        std::vector<byte> plain(body->size() - TicketKeys::Overhead);   // unmanaged, zeroed
        struct Zero {
            std::vector<byte>& v;
            ~Zero() {
                crypto::detail::secure_zero(v.data(), v.size());
            }
        } zero{plain};
        auto opened = _settings.tickets->open(*body, reinterpret_cast<uint8_t*>(plain.data()));
        if (!opened) {
            return false;
        }
        auto t = read_ticket_content12(bytes_of(plain.data(), *opened));
        if (!t || !known12(Cipher(t->cipher)) || !ch.cipher_suites.contains(t->cipher) || !_has(_settings.ciphers, t->cipher) || !curve12(t->group)) {
            return false;
        }
        if (std::memcmp(t->trust.data(), _settings.trust, TicketTrustSize) != 0) {
            return false;   // made under another trust (client_roots, client_auth, revocation)
        }
        const time::datetime now = _clock();
        const int64_t now_ms = now.unix_milli();
        if (now_ms < t->issued_ms || now_ms - t->issued_ms > int64_t(t->lifetime) * 1000) {
            return false;
        }
        const auto name = sni.as_string_view();
        if (t->server_name.size() != name.size() || std::memcmp(t->server_name.data(), name.data(), name.size()) != 0) {
            return false;
        }
        crypto::x509::chain certificates;
        Reader list(t->certificates);
        while (!list.empty()) {
            Bytes der;
            (void)list.vec24(der, 1, 0xFFFFFF);   // read once already: cannot fail
            auto c = crypto::x509::certificate::parse(der);
            if (!c) {
                return false;
            }
            certificates.push_back(std::move(*c));
        }
        if (_settings.client_auth == 2 && certificates.empty()) {
            return false;
        }
        if (!certificates.empty() && (now < certificates[0].not_before() || now > certificates[0].not_after())) {
            return false;
        }
        sgcl::detail::copy_bytes(_s->master.bytes, t->master.data(), MasterSize12);
        _s->master.size = uint8_t(MasterSize12);
        ZeroingProbe::on_secret(_s->master);
        _result.cipher = Cipher(t->cipher);
        _result.group = Group(t->group);
        _result.resumed = true;
        _result.peer_certificates = certificates;
        _hash = hash_of(_result.cipher);
        return true;
    }

    // The suite and the identity together: the first suite of the settings
    // that is a 1.2 suite the client offers, with an identity of its kind
    // one of whose schemes it takes. The identities for the client's SNI
    // first, then any (the name is never traded for anything); within each,
    // first those whose ECDSA curve the client supports (RFC 8422 §5.1),
    // then without that rule (as Go's server with one certificate: a client
    // of X25519 alone is served by a P-256 leaf, the signature being the
    // scheme's to agree on). What each identity is to this hello (its name,
    // its scheme, its curve) is worked out once, before the rounds, and so
    // is which of the settings' suites the client offers: the client's lists
    // are scanned once per identity and per suite, not per round. Then the
    // curve of the key exchange
    expected<void, Alert> ServerHandshake::_choose12(const ClientHello& ch, const string& sni, const U16List& schemes, const U16List& groups) noexcept {
        using crypto::x509::key_kind;
        if (_settings.identities.empty()) {
            return unexpected(_alert(AlertDescription::internal_error, "a server without an identity"));
        }
        struct Fit {
            uint16_t scheme = 0;      // 0: none the client takes (or no leaf)
            bool named = false;       // its leaf is for the SNI
            bool curve = true;        // not ECDSA, or its curve among the client's groups
            bool rsa = false, ecc = false;
        };
        std::vector<Fit> fits(_settings.identities.size());   // as many as the settings' identities
        for (size_t i = 0; i < fits.size(); ++i) {
            const ServerIdentity& id = _settings.identities[i];
            if (!id.leaf) {
                continue;
            }
            const key_kind k = id.leaf->public_key().kind();
            Fit& f = fits[i];
            f.rsa = k == key_kind::rsa;
            f.ecc = k == key_kind::p256 || k == key_kind::p384 || k == key_kind::p521 || k == key_kind::ed25519 || k == key_kind::ed448;
            const uint16_t curve = curve_of(k);
            f.curve = !curve || groups.contains(curve);
            f.named = !sni.empty() && id.leaf->verify_hostname(sni);
            f.scheme = f.rsa || f.ecc ? _scheme12(id, schemes) : 0;
        }
        std::vector<uint16_t> offered;   // the settings' 1.2 suites the client offers, in the settings' order
        for (uint16_t c : _settings.ciphers) {
            if (known12(Cipher(c)) && ch.cipher_suites.contains(c)) {
                offered.push_back(c);
            }
        }
        bool chosen = false;
        for (int round = 0; round < 4 && !chosen; ++round) {
            const bool named = round < 2;           // the SNI's identities, in both forms, before any other
            const bool curves = round % 2 == 0;
            for (uint16_t c : offered) {
                if (chosen) {
                    break;
                }
                const bool rsa = rsa_suite(Cipher(c));
                for (size_t i = 0; i < fits.size(); ++i) {
                    const Fit& f = fits[i];
                    if (!f.scheme || (named && !f.named) || !(rsa ? f.rsa : f.ecc) || (curves && !f.curve)) {
                        continue;
                    }
                    _result.cipher = Cipher(c);
                    _result.identity = i;
                    _result.scheme = f.scheme;
                    chosen = true;
                    break;
                }
            }
        }
        if (!chosen) {
            return unexpected(_alert(AlertDescription::handshake_failure, "no TLS 1.2 cipher suite in common with a certificate the client takes"));
        }
        for (uint16_t g : _settings.groups) {
            if (curve12(g) && groups.contains(g)) {
                _result.group = Group(g);
                return {};
            }
        }
        return unexpected(_alert(AlertDescription::handshake_failure, "no curve in common for the TLS 1.2 key exchange"));
    }

    // The scheme the identity signs the ServerKeyExchange with: the first of
    // its own the client offers (curve-bound for ECDSA, as 1.3's), then for
    // an RSA key PKCS #1 v1.5; 0: none
    uint16_t ServerHandshake::_scheme12(const ServerIdentity& id, const U16List& offered) const noexcept {
        for (uint16_t s : id.schemes) {
            if (offered.contains(s)) {
                return s;
            }
        }
        if (id.leaf && id.leaf->public_key().kind() == crypto::x509::key_kind::rsa) {
            for (uint16_t s : Pkcs1Schemes) {
                if (offered.contains(s)) {
                    return s;
                }
            }
        }
        return 0;
    }

    // ServerHello, Certificate, [CertificateStatus], ServerKeyExchange,
    // [CertificateRequest], ServerHelloDone, one send in the clear
    expected<void, Alert> ServerHandshake::_server_flight12() {
        const ServerIdentity& id = _settings.identities[_result.identity];
        _entropy(_s->random, 32);
        if (_takes13()) {
            std::memcpy(_s->random + 24, Downgrade12, 8);   // RFC 8446 §4.1.3
        }
        _s->shares.clear();
        _s->shares.add(_result.group, _entropy);   // the private key, to the ClientKeyExchange
        std::vector<byte> staple;
        if (_status_requested && id.staple) {
            staple = id.staple->current(_clock().unix_seconds());
        }
        _result.staple_sent = !staple.empty();
        auto& out = _step.out;
        Builder w(out);
        const size_t flight = out.size();
        size_t at = out.size();
        write_server_hello(w, bytes_of(_s->random, 32), Bytes(), uint16_t(_result.cipher), [&](Builder& w) noexcept {
            if (_reneg12) {
                auto e = w.extension(RenegotiationInfo);
                w.u8(0);
            }
            {
                auto e = w.extension(ExtensionType::extended_master_secret);
            }
            if (_points12) {
                auto e = w.extension(ExtensionType::ec_point_formats);
                auto l = w.block8();
                w.u8(0);   // uncompressed
            }
            if (!_result.server_name.empty()) {
                auto e = w.extension(ExtensionType::server_name);   // empty: the name was used (RFC 6066 §3)
            }
            if (!_result.alpn.empty()) {
                auto e = w.extension(ExtensionType::application_layer_protocol_negotiation);
                auto list = w.block16();
                auto v = _result.alpn.as_string_view();
                auto one = w.block8();
                w.bytes(v.data(), v.size());
            }
            if (_ticket12) {
                auto e = w.extension(SessionTicket);   // empty: a NewSessionTicket follows (RFC 5077 §3.2)
            }
            if (_result.staple_sent) {
                auto e = w.extension(ExtensionType::status_request);   // empty: a CertificateStatus follows (RFC 6066 §8)
            }
            if (_result.srtp_profile) {
                auto e = w.extension(ExtensionType::use_srtp);
                const uint16_t one[1] = {_result.srtp_profile};
                write_use_srtp(w, one);
            }
        }, _settings.dtls ? Dtls12 : Tls12);
        _add12(at);
        at = out.size();
        write_certificate12(w, id.chain);
        _add12(at);
        if (_result.staple_sent) {
            at = out.size();
            write_certificate_status12(w, bytes_of(staple.data(), staple.size()));
            _add12(at);
        }
        // ServerKeyExchange: the signature over client_random,
        // server_random and the parameters (RFC 8422 §5.4)
        std::vector<byte> signed_part(64);
        std::memcpy(signed_part.data(), _s->client_random, sizeof _s->client_random);   // 32 bytes
        std::memcpy(signed_part.data() + 32, _s->random, sizeof _s->random);   // 32 bytes
        {
            Builder p(signed_part);
            write_ec_params12(p, uint16_t(_result.group), _s->shares.public_share(0));
        }
        at = out.size();
        IdentitySign signed_by = IdentitySign::failed;
        write_server_key_exchange12(w, bytes_of(signed_part.data() + 64, signed_part.size() - 64), _result.scheme, [&](Builder& w) {
            signed_by = identity_sign(id, _result.scheme, bytes_of(signed_part.data(), signed_part.size()), w);
        });
        if (signed_by != IdentitySign::made) {
            return unexpected(not_signed(signed_by));
        }
        _add12(at);
        if (_settings.client_auth) {
            at = out.size();
            _write_certificate_request12(w);
            _add12(at);
        }
        at = out.size();
        write_server_hello_done(w);
        _add12(at);
        _push_send(Epoch::initial, flight, out.size() - flight);
        _state = _settings.client_auth ? State::wait12_certificate : State::wait12_key_exchange;
        return {};
    }

    // CertificateRequest (§7.4.4): rsa_sign and ecdsa_sign, the schemes
    // taken, the subjects of the client roots as the authorities (as many
    // as the list holds), as 1.3's request
    void ServerHandshake::_write_certificate_request12(Builder& w) noexcept {
        write_certificate_request12(w, bytes_of(RequestTypes12, sizeof RequestTypes12), RequestSchemes, [&](Builder& w) noexcept {
            if (!_settings.client_roots) {
                return;
            }
            size_t used = 0;
            for (const auto& c : _settings.client_roots->certificates()) {
                auto subject = c.raw_subject();
                if (subject.empty() || subject.size() > 0xFFFF || used + 2 + subject.size() > 0xFFFF) {
                    continue;
                }
                used += 2 + subject.size();
                auto one = w.block16();
                w.bytes(subject);
            }
        });
    }

    // The abbreviated handshake (§7.3 figure 2): ServerHello echoing the
    // client's session id (RFC 5077 §3.4), change_cipher_spec, Finished
    // under the new keys
    void ServerHandshake::_resumed_flight12() {
        _entropy(_s->random, 32);
        if (_takes13()) {
            std::memcpy(_s->random + 24, Downgrade12, 8);
        }
        auto& out = _step.out;
        Builder w(out);
        size_t at = out.size();
        write_server_hello(w, bytes_of(_s->random, 32), bytes_of(_session_id, _session_id_size), uint16_t(_result.cipher), [&](Builder& w) noexcept {
            if (_reneg12) {
                auto e = w.extension(RenegotiationInfo);
                w.u8(0);
            }
            {
                auto e = w.extension(ExtensionType::extended_master_secret);
            }
            if (_points12) {
                auto e = w.extension(ExtensionType::ec_point_formats);
                auto l = w.block8();
                w.u8(0);
            }
            if (!_result.alpn.empty()) {
                auto e = w.extension(ExtensionType::application_layer_protocol_negotiation);
                auto list = w.block16();
                auto v = _result.alpn.as_string_view();
                auto one = w.block8();
                w.bytes(v.data(), v.size());
            }
            if (_result.srtp_profile) {
                auto e = w.extension(ExtensionType::use_srtp);
                const uint16_t one[1] = {_result.srtp_profile};
                write_use_srtp(w, one);
            }
        }, _settings.dtls ? Dtls12 : Tls12);
        _add12(at);
        _push_send(Epoch::initial, at, out.size() - at);
        _keys12();
        _push_ccs();
        _push_install12(Action::Kind::install_write, _s->server_keys);
        uint8_t h[MaxHashSize], mine[12];
        _s->transcript->value_to(h);
        finished12(_hash, mine, _s->master, false, bytes_of(h, hash_size(_hash)));
        at = out.size();
        write_finished(w, bytes_of(mine, 12));
        crypto::detail::secure_zero(mine, sizeof mine);
        _add12(at);
        _push_send(Epoch::application, at, out.size() - at);
        _state = State::wait12_resumed_ccs;
    }

    void ServerHandshake::_add12(size_t at) noexcept {
        const auto& out = _step.out;
        _add12_seq(bytes_of(out.data() + at, out.size() - at), _dtls_out_seq++);
    }

    void ServerHandshake::_add12(const Bytes& m) noexcept {
        _add12_seq(m, _dtls_in_seq);
    }

    // DTLS 1.2 (RFC 6347 §4.2.6): each message with the DTLS header as if it
    // were one fragment — type, length, message_seq, offset 0, length
    void ServerHandshake::_add12_seq(const Bytes& m, uint16_t seq) noexcept {
        if (!_settings.dtls || m.size() < 4) {
            _s->transcript->update(m);
            if (_keep12) {
                _s->messages.insert(_s->messages.end(), m.data(), m.data() + m.size());
            }
            return;
        }
        const uint8_t header[12] = {uint8_t(m[0]), uint8_t(m[1]), uint8_t(m[2]), uint8_t(m[3]), uint8_t(seq >> 8), uint8_t(seq), 0, 0, 0, uint8_t(m[1]), uint8_t(m[2]), uint8_t(m[3])};
        _s->transcript->update(bytes_of(header, 12));
        _s->transcript->update(m.subspan(4, m.size() - 4));
        if (_keep12) {
            _s->messages.insert(_s->messages.end(), reinterpret_cast<const byte*>(header), reinterpret_cast<const byte*>(header) + 12);
            _s->messages.insert(_s->messages.end(), m.data() + 4, m.data() + m.size());
        }
    }

    // The key block (§6.3) of the master secret and both randoms, the key
    // log's line, the exporter's secret (RFC 5705)
    void ServerHandshake::_keys12() {
        key_block12(_result.cipher, _s->client_keys, _s->server_keys, _s->master, bytes_of(_s->client_random, 32), bytes_of(_s->random, 32));
        log_key(_settings.key_log, "CLIENT_RANDOM", _s->client_random, _s->master);
        std::memcpy(_exporter.bytes, _s->master.bytes, sizeof _exporter.bytes);
        _exporter.size = _s->master.size;
        std::memcpy(_randoms, _s->client_random, 32);
        std::memcpy(_randoms + 32, _s->random, 32);
        _exporter12 = true;
        _exportable = true;
    }

    // The keys of a direction as TLS 1.2's install action carries them (the
    // AEAD's key and its fixed IV), then zeroed here
    void ServerHandshake::_push_install12(Action::Kind kind, Secret& s) noexcept {
        Action a{kind, Epoch::application, _result.cipher};
        a.tls12 = true;
        std::memcpy(a.secret.bytes, s.bytes, sizeof s.bytes);
        a.secret.size = s.size;
        _step.actions.push_back(std::move(a));
        s.wipe();
    }

    expected<void, Alert> ServerHandshake::_feed12(HandshakeType type, const Bytes& message, const Bytes& body) {
        switch (_state) {
        case State::wait12_certificate:
            if (type == HandshakeType::certificate) {
                return _client_certificate12(message, body);
            }
            break;
        case State::wait12_key_exchange:
            if (type == HandshakeType::client_key_exchange) {
                return _client_key_exchange12(message, body);
            }
            break;
        case State::wait12_certificate_verify:
            if (type == HandshakeType::certificate_verify) {
                return _certificate_verify12(message, body);
            }
            break;
        case State::wait12_finished:
        case State::wait12_resumed_finished:
            if (type == HandshakeType::finished) {
                return _finished12(message, body);
            }
            break;
        default:
            break;   // a message before the client's change_cipher_spec
        }
        return unexpected(_alert(AlertDescription::unexpected_message, "a handshake message out of order"));
    }

    // The client's Certificate (§7.4.6): none where one is required is
    // handshake_failure (1.2 has no certificate_required); a chain verified
    // as 1.3's, its CertificateVerify then expected
    expected<void, Alert> ServerHandshake::_client_certificate12(const Bytes& message, const Bytes& body) {
        auto c = read_certificate12(body);
        if (!c) {
            return unexpected(c.error());
        }
        if (c->count == 0) {
            if (_settings.client_auth == 2) {
                return unexpected(_alert(AlertDescription::handshake_failure, "no client certificate where one is required (RFC 5246 §7.4.6)"));
            }
            _add12(message);
            _keep12 = false;   // no CertificateVerify comes
            std::vector<byte>().swap(_s->messages);
            _state = State::wait12_key_exchange;
            return {};
        }
        crypto::x509::chain chain;
        bool parsed = true;
        c->each([&](const Bytes& der) noexcept {
            auto cert = crypto::x509::certificate::parse(der);
            if (cert) {
                chain.push_back(std::move(*cert));
            } else {
                parsed = false;
            }
        });
        if (!parsed) {
            return unexpected(_alert(AlertDescription::bad_certificate, "a client certificate that does not parse"));
        }
        if (auto v = _verify_client_chain(chain); !v) {
            return v;
        }
        _client_chain12 = true;
        _add12(message);
        _state = State::wait12_key_exchange;
        return {};
    }

    // ClientKeyExchange (RFC 8422 §5.7): a point of the curve chosen, of
    // its size and form and valid on it (illegal_parameter otherwise); the
    // extended master secret over the session hash through this message
    // (RFC 7627 §4), the key block
    expected<void, Alert> ServerHandshake::_client_key_exchange12(const Bytes& message, const Bytes& body) {
        auto point = read_client_key_exchange12(body);
        if (!point) {
            return unexpected(point.error());
        }
        const Group g = _result.group;
        if (point->size() != client_share_size(g) || (g != Group::x25519 && g != Group::x448 && uint8_t((*point)[0]) != 4)) {
            return unexpected(_alert(AlertDescription::illegal_parameter, "a ClientKeyExchange's point of the wrong size or form"));
        }
        auto shared = _s->shares.shared(g, *point);
        _s->shares.clear();
        if (!shared) {
            return unexpected(shared.error());
        }
        ZeroingProbe::on_secret(shared->bytes, shared->size);
        _add12(message);
        uint8_t h[MaxHashSize];
        _s->transcript->value_to(h);   // the session hash (RFC 7627 §3)
        extended_master_secret(_hash, _s->master, shared->view(), bytes_of(h, hash_size(_hash)));
        ZeroingProbe::on_secret(_s->master);
        _keys12();
        if (_client_chain12) {
            _state = State::wait12_certificate_verify;
            return {};
        }
        _keep12 = false;
        std::vector<byte>().swap(_s->messages);
        _state = State::wait12_ccs;
        return {};
    }

    // The client's CertificateVerify (§7.4.8): a scheme of the request,
    // the signature over every message before it under the leaf's key
    expected<void, Alert> ServerHandshake::_certificate_verify12(const Bytes& message, const Bytes& body) noexcept {
        auto cv = read_certificate_verify(body);
        if (!cv) {
            return unexpected(cv.error());
        }
        if (!_has(RequestSchemes, cv->scheme)) {
            return unexpected(_alert(AlertDescription::illegal_parameter, "the client's CertificateVerify with a scheme not asked for"));
        }
        if (auto v = verify12(cv->scheme, _result.peer_certificates[0].public_key(), bytes_of(_s->messages.data(), _s->messages.size()), cv->signature); !v) {
            return unexpected(v.error());
        }
        _keep12 = false;
        std::vector<byte>().swap(_s->messages);
        _add12(message);
        _state = State::wait12_ccs;
        return {};
    }

    // The client's Finished (§7.4.9, constant time; decrypt_error); after a
    // full handshake the server's flight: [NewSessionTicket],
    // change_cipher_spec, Finished. Established either way
    expected<void, Alert> ServerHandshake::_finished12(const Bytes& message, const Bytes& body) noexcept {
        auto f = read_finished(body, 12);
        if (!f) {
            return unexpected(f.error());
        }
        const size_t n = hash_size(_hash);
        uint8_t h[MaxHashSize], expected_data[12];
        _s->transcript->value_to(h);
        finished12(_hash, expected_data, _s->master, true, bytes_of(h, n));
        const bool ok = crypto::constant_time::equal(bytes_of(expected_data, 12), *f);
        crypto::detail::secure_zero(expected_data, sizeof expected_data);
        if (!ok) {
            return unexpected(_alert(AlertDescription::decrypt_error, "the client's Finished does not verify"));
        }
        _add12(message);
        if (_state == State::wait12_finished) {
            if (_ticket12) {
                _issue_ticket12();
            }
            _push_ccs();
            _push_install12(Action::Kind::install_write, _s->server_keys);
            uint8_t mine[12];
            _s->transcript->value_to(h);
            finished12(_hash, mine, _s->master, false, bytes_of(h, n));
            auto& out = _step.out;
            const size_t at = out.size();
            Builder w(out);
            write_finished(w, bytes_of(mine, 12));
            crypto::detail::secure_zero(mine, sizeof mine);
            _add12(at);
            _push_send(Epoch::application, at, out.size() - at);
        }
        _step.actions.push_back(Action{Action::Kind::established});
        _wipe();
        _state = State::connected;
        return {};
    }

    // NewSessionTicket (RFC 5077 §3.3), announced by the ServerHello: the
    // session sealed under the ticket keys (its suite, the time, the
    // lifetime, the master secret, the client's chain, the trust, the curve,
    // the name), the lifetime as its hint; an empty ticket when the client's
    // chain makes it larger than MaxTicket (§3.3: a server may send one)
    void ServerHandshake::_issue_ticket12() noexcept {
        const int64_t now_ms = _clock().unix_milli();
        std::vector<byte> ticket;
        const auto name = _result.server_name.as_string_view();
        // the master secret's buffer reserved at its exact size, so that it
        // never grows and leaves a piece of the secret in a freed block
        const size_t size = ticket_content_size12(_result.peer_certificates, name.size());
        if (size + TicketKeys::Overhead <= MaxTicket) {
            std::vector<byte> content;
            content.reserve(size);
            {
                Builder c(content);
                write_ticket_content12(c, uint16_t(_result.cipher), now_ms, _settings.ticket_lifetime, _s->master, _result.peer_certificates, _settings.trust,
                                       uint16_t(_result.group), bytes_of(name.data(), name.size()));
            }
            assert(content.size() == size && content.capacity() >= size);
            (void)_settings.tickets->seal(ticket, bytes_of(content.data(), content.size()), now_ms, int64_t(_settings.ticket_lifetime) * 1000, _entropy);   // false (closed): the empty ticket
            crypto::detail::secure_zero(content.data(), content.size());
        }
        auto& out = _step.out;
        const size_t at = out.size();
        Builder w(out);
        write_new_session_ticket12(w, _settings.ticket_lifetime, bytes_of(ticket.data(), ticket.size()));
        _add12(at);
        _push_send(Epoch::initial, at, out.size() - at);
    }

    expected<void, Alert> ServerHandshake::_after12(HandshakeType type) noexcept {
        if (type == HandshakeType::client_hello) {
            return unexpected(_alert(AlertDescription::no_renegotiation, "a renegotiation (a ClientHello after the handshake) refused (RFC 5746)"));
        }
        return unexpected(_alert(AlertDescription::unexpected_message, "a handshake message after a TLS 1.2 handshake"));
    }

    void ServerHandshake::_wipe12() noexcept {
        _s->shares.clear();
        _s->master.wipe();
        _s->client_keys.wipe();
        _s->server_keys.wipe();
        _keep12 = false;
        std::vector<byte>().swap(_s->messages);
    }
}
