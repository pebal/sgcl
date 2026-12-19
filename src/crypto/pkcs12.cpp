//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/pkcs12.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/asn1.h>
#include <src/crypto/detail/key_gate.h>
#include <src/crypto/detail/pbe.h>
#include <src/crypto/pkcs12_state.h>
#include <src/crypto/detail/owned_bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto {
    namespace pbe = detail::pbe;
}

namespace sgcl::inline v1::crypto {
    namespace detail {
        bool Pkcs12Key::read(span<const byte> der) {
            if (auto k = ed25519::private_key::from_pkcs8_der(der)) {
                ed25519.emplace(std::move(*k));
                kind = x509::key_kind::ed25519;
            } else if (auto a = p256::private_key::from_pkcs8_der(der)) {
                p256.emplace(std::move(*a));
                kind = x509::key_kind::p256;
            } else if (auto b = p384::private_key::from_pkcs8_der(der)) {
                p384.emplace(std::move(*b));
                kind = x509::key_kind::p384;
            } else if (auto c = p521::private_key::from_pkcs8_der(der)) {
                p521.emplace(std::move(*c));
                kind = x509::key_kind::p521;
            } else if (auto e = ed448::private_key::from_pkcs8_der(der)) {
                ed448.emplace(std::move(*e));
                kind = x509::key_kind::ed448;
            } else if (auto r = rsa::private_key::from_pkcs8_der(der)) {
                rsa.emplace(std::move(*r));
                kind = x509::key_kind::rsa;
            } else {
                return false;
            }
            pkcs8 = secret_bytes(der.size());
            sgcl::detail::copy_bytes(pkcs8.as_span().data(), der.data(), der.size());
            const auto spki = signer().public_key_der();
            const auto* p = reinterpret_cast<const unsigned char*>(spki.data());
            public_der.assign(p, p + spki.size());
            return true;
        }

        void Pkcs12Key::wipe() noexcept {
            p256.reset();   // each kind's destructor zeroes its key
            p384.reset();
            p521.reset();
            ed25519.reset();
            ed448.reset();
            rsa.reset();
            pkcs8.resize(0);   // the bytes zeroed, then the block let go (zeroed again)
            pkcs8 = secret_bytes();
        }

        void Pkcs12State::wipe() noexcept {
            if (key) {
                key->wipe();
            }
            for (auto& e : secrets) {
                e.value.resize(0);
                e.value = secret_bytes();
            }
        }

        auto Pkcs12Key::signer() const -> x509::signing_key {
            switch (kind) {
                case x509::key_kind::p256: return x509::signing_key(*p256);
                case x509::key_kind::p384: return x509::signing_key(*p384);
                case x509::key_kind::p521: return x509::signing_key(*p521);
                case x509::key_kind::ed25519: return x509::signing_key(*ed25519);
                case x509::key_kind::ed448: return x509::signing_key(*ed448);
                case x509::key_kind::rsa: return x509::signing_key(*rsa);
                case x509::key_kind::none: break;
            }
            throw logic_error("sgcl::crypto::pkcs12: the file holds no private key");
        }

        namespace p12 {
            optional<hash_id> digest_of(const oid& o) noexcept {
                if (o == d_sha1 || o == hmac_sha1) {
                    return hash_id::sha1;
                }
                if (o == d_sha224 || o == hmac_sha224) {
                    return hash_id::sha224;
                }
                if (o == d_sha256 || o == hmac_sha256) {
                    return hash_id::sha256;
                }
                if (o == d_sha384 || o == hmac_sha384) {
                    return hash_id::sha384;
                }
                if (o == d_sha512 || o == hmac_sha512) {
                    return hash_id::sha512;
                }
                return nullopt;
            }

            secret_bytes hmac_of(hash_id h, span<const byte> key, span<const byte> data) {
                return visit_hash(h, [&](auto t) {
                    auto tag = hmac<typename decltype(t)::type>::of(data, key);
                    secret_bytes out(tag.size());
                    sgcl::detail::copy_bytes(out.as_span().data(), tag.data(), tag.size());
                    return out;
                });
            }

            // the prefix of the module's errors and the one answer after a
            // decryption no MAC authenticated (RULES 14.32)
            constexpr std::string_view Who = "sgcl::crypto::pkcs12: ";
            constexpr std::string_view Wrong = "the content does not decrypt (a wrong password?)";

            pbe::Limits limits_of(const pkcs12::options& o) noexcept {
                pbe::Limits l;
                l.each = o.max_iterations;
                l.left = o.max_total_iterations;
                l.who = Who;
                l.wrong = Wrong;
                l.each_name = "max_iterations";
                l.left_name = "max_total_iterations";
                return l;
            }

            Attributes attributes_of(const asn1& bag) {
                Attributes a;
                if (bag.size() < 3 || !bag[2].is(asn1::type::set)) {
                    return a;
                }
                for (const asn1 attr : bag[2]) {
                    if (!attr.is(asn1::type::sequence) || attr.size() != 2 || !attr[1].is(asn1::type::set) || attr[1].empty()) {
                        continue;
                    }
                    auto t = attr[0].as_oid();
                    if (t == optional<oid>(friendly_name)) {
                        if (auto s = attr[1][0].as_string()) {
                            a.friendly_name = *s;
                        }
                    } else if (t == optional<oid>(local_key_id)) {
                        if (auto b = attr[1][0].as_bytes()) {
                            const auto* p = reinterpret_cast<const uint8_t*>(b->data());
                            a.local_key_id.assign(p, p + b->size());
                        }
                    }
                }
                return a;
            }

            namespace {
                // asn1::parse(bytes, asn1::ber), the definite form a BER part
                // needs written into `into`, which zeroes it when the scope
                // that holds it ends, after every element read from it: a
                // part of the file that may hold a key bag or a secret bag in
                // the clear is never left in a buffer nobody zeroes (RULES
                // 3.17, DESIGN 843); a part in DER is read where it lies
                expected<asn1, asn1::error> parse_ber(const slice<const byte>& bytes, crypto::detail::ZeroedBytes& into) noexcept {
                    return encoding::detail::Asn1Walk::parse(bytes, asn1::ber, into.bytes);
                }

                // A PrivateKeyInfo of a secret (Java's): { version, { algorithm }, OCTET STRING key },
                // read with DER where the plaintext lies, the key copied to plain memory
                expected<Secret, error> secret_of_pki(const slice<const byte>& pki, std::string name) {
                    auto r = asn1::parse(pki);
                    if (!r || !r->is(asn1::type::sequence) || r->size() < 3 || !(*r)[1].is(asn1::type::sequence) || (*r)[1].size() < 1 ||
                        !(*r)[2].is(asn1::type::octet_string)) {
                        return unexpected(bad("a secret bag whose key does not read"));
                    }
                    auto alg = (*r)[1][0].as_oid();
                    auto value = (*r)[2].as_bytes();
                    if (!alg || !value) {
                        return unexpected(bad("a secret bag whose key does not read"));
                    }
                    Secret out{std::move(name), std::string(alg->to_string().as_string_view()), secret_bytes(value->size())};
                    if (!value->empty()) {
                        sgcl::detail::copy_bytes(out.value.as_span().data(), value->data(), value->size());
                    }
                    return out;
                }

                expected<void, error> read_secret_bag(const asn1& bag, const asn1& value, span<const byte> password, pbe::Limits& limits,
                                                      Found& f) {
                    if (!value.is(asn1::type::sequence) || value.size() != 2 || !value[1].is_context(0) || value[1].size() != 1) {
                        return unexpected(bad("a SecretBag that does not read"));
                    }
                    auto type = value[0].as_oid();
                    if (!type) {
                        return unexpected(bad("a SecretBag that does not read"));
                    }
                    std::string name(attributes_of(bag).friendly_name.as_string_view());
                    const asn1 inner = value[1][0];
                    if (*type == shrouded_key_bag) {
                        // Java's: an EncryptedPrivateKeyInfo in an OCTET STRING
                        auto der = inner.as_bytes();
                        if (!der || !inner.is(asn1::type::octet_string)) {
                            return unexpected(bad("a secret bag whose value is not an EncryptedPrivateKeyInfo"));
                        }
                        auto parsed = asn1::parse(*der, asn1::ber);
                        if (!parsed || !parsed->is(asn1::type::sequence) || parsed->size() != 2 || !(*parsed)[1].is(asn1::type::octet_string)) {
                            return unexpected(bad("a secret bag whose value is not an EncryptedPrivateKeyInfo"));
                        }
                        const asn1 epki = *parsed;
                        auto plain = pbe::decrypt(epki[0], *epki[1].as_bytes(), password, limits);
                        if (!plain) {
                            return unexpected(plain.error());
                        }
                        f.decrypted = true;
                        // after the decryption: as it is under a MAC that
                        // verified, the padding's own answer without one
                        // (RULES 14.32)
                        auto pki = pbe::key_sequence(std::move(*plain));
                        if (!pki) {
                            return unexpected(limits.not_plaintext("a secret bag whose key does not read"));
                        }
                        const crypto::detail::ZeroedBytes copy(pki->as_span());
                        auto s = secret_of_pki(copy.as_slice(), std::move(name));
                        if (!s) {
                            return unexpected(limits.of_plaintext(s.error()));
                        }
                        f.secrets.push_back(std::move(*s));
                        return {};
                    }
                    if (*type == key_bag) {
                        auto der = inner.as_bytes();
                        if (!der || !inner.is(asn1::type::octet_string)) {
                            return unexpected(bad("a secret bag whose value is not a PrivateKeyInfo"));
                        }
                        auto s = secret_of_pki(*der, std::move(name));
                        if (!s) {
                            return unexpected(s.error());
                        }
                        f.secrets.push_back(std::move(*s));
                        return {};
                    }
                    // another type: kept, its type as the algorithm, the value's
                    // OCTET STRING content (or its whole encoding)
                    auto raw = inner.is(asn1::type::octet_string) ? *inner.as_bytes() : inner.bytes();
                    Secret out{std::move(name), std::string(type->to_string().as_string_view()), secret_bytes(raw.size())};
                    if (!raw.empty()) {
                        sgcl::detail::copy_bytes(out.value.as_span().data(), raw.data(), raw.size());
                    }
                    f.secrets.push_back(std::move(out));
                    return {};
                }
            }

            expected<void, error> read_bags(const asn1& safe, span<const byte> password, pbe::Limits& limits, Found& f) {
                // the SafeContents and the nested ones on an explicit stack,
                // each with the index of its next bag: the file's order kept
                asn1 stack[MaxNesting + 1];
                size_t at[MaxNesting + 1] = {};
                int depth = 0;
                stack[0] = safe;
                if (!safe.is(asn1::type::sequence)) {
                    return unexpected(bad("SafeContents that are not a SEQUENCE"));
                }
                while (depth >= 0) {
                    if (at[depth] >= stack[depth].size()) {
                        --depth;
                        continue;
                    }
                    const asn1 bag = stack[depth][at[depth]++];
                    if (!bag.is(asn1::type::sequence) || bag.size() < 2 || bag.size() > 3 || !bag[1].is_context(0) || bag[1].size() != 1) {
                        return unexpected(bad("a SafeBag that does not read"));
                    }
                    auto id = bag[0].as_oid();
                    const asn1 value = bag[1][0];
                    if (id == optional<oid>(cert_bag)) {
                        if (!value.is(asn1::type::sequence) || value.size() != 2 || !value[1].is_context(0) || value[1].size() != 1) {
                            return unexpected(bad("a CertBag that does not read"));
                        }
                        if (value[0].as_oid() != optional<oid>(x509_certificate)) {
                            continue;   // an SDSI certificate: passed over
                        }
                        auto der = value[1][0].as_bytes();
                        if (!der || !value[1][0].is(asn1::type::octet_string)) {
                            return unexpected(bad("a CertBag that does not read"));
                        }
                        auto c = x509::certificate::parse(*der);
                        if (!c) {
                            return unexpected(error(errc::malformed, string("sgcl::crypto::pkcs12: a certificate that does not parse: ") + c.error().message()));
                        }
                        f.certificates.emplace_back(std::move(*c), attributes_of(bag));
                    } else if (id == optional<oid>(shrouded_key_bag) || id == optional<oid>(key_bag)) {
                        if (f.key) {
                            continue;   // the first key is the file's
                        }
                        auto key = std::make_unique<Pkcs12Key>();
                        if (id == optional<oid>(key_bag)) {
                            if (!key->read(value.bytes())) {
                                return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: a private key of a kind the module does not have")));
                            }
                        } else {
                            if (!value.is(asn1::type::sequence) || value.size() != 2 || !value[1].is(asn1::type::octet_string)) {
                                return unexpected(bad("an EncryptedPrivateKeyInfo that does not read"));
                            }
                            auto plain = pbe::decrypt(value[0], *value[1].as_bytes(), password, limits);
                            if (!plain) {
                                return unexpected(plain.error());
                            }
                            f.decrypted = true;
                            // the PrivateKeyInfo as DER, its BER written in the
                            // definite form (pbe::key_sequence)
                            auto der = pbe::key_sequence(std::move(*plain));
                            if (!der) {
                                // malformed under a MAC that verified the
                                // password; without one the padding's own
                                // answer (RULES 14.32)
                                return unexpected(limits.not_plaintext("a shrouded key bag decrypts, but to bytes that are not a PrivateKeyInfo"));
                            }
                            if (!key->read(der->as_span())) {
                                // a key of a kind the module does not have reads,
                                // without a MAC, as a wrong password (RULES 14.32)
                                return unexpected(limits.of_plaintext(
                                    error(errc::unsupported, string("sgcl::crypto::pkcs12: a private key of a kind the module does not have"))));
                            }
                        }
                        f.key = std::move(key);
                        f.key_attributes = attributes_of(bag);
                    } else if (id == optional<oid>(secret_bag)) {
                        if (auto r = read_secret_bag(bag, value, password, limits, f); !r) {
                            return unexpected(r.error());
                        }
                    } else if (id == optional<oid>(safe_contents_bag)) {
                        if (!value.is(asn1::type::sequence)) {
                            return unexpected(bad("nested SafeContents that are not a SEQUENCE"));
                        }
                        if (depth + 1 > MaxNesting) {
                            return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: SafeContents nested deeper than 8")));
                        }
                        ++depth;
                        stack[depth] = value;
                        at[depth] = 0;
                    }
                    // CRL bags: passed over
                }
                return {};
            }

            x509::chain order(Found& f) {
                x509::chain out;
                const size_t n = f.certificates.size();
                if (n == 0) {
                    return out;
                }
                std::vector<bool> used(n, false);
                size_t leaf = n;
                if (f.key && !f.key_attributes.local_key_id.empty()) {
                    for (size_t i = 0; i < n && leaf == n; ++i) {
                        const auto& id = f.certificates[i].second.local_key_id;
                        if (id.size() == f.key_attributes.local_key_id.size() &&
                            std::memcmp(id.data(), f.key_attributes.local_key_id.data(), id.size()) == 0) {
                            leaf = i;
                        }
                    }
                }
                if (f.key && leaf == n) {
                    const auto& spki = f.key->public_der;
                    for (size_t i = 0; i < n && leaf == n; ++i) {
                        auto c = f.certificates[i].first.raw_subject_public_key_info();
                        if (c.size() == spki.size() && std::memcmp(c.data(), spki.data(), spki.size()) == 0) {
                            leaf = i;
                        }
                    }
                }
                if (leaf == n) {
                    leaf = 0;
                }
                out.push_back(f.certificates[leaf].first);
                used[leaf] = true;
                for (size_t step = 1; step < n; ++step) {
                    const auto issuer = out.back().raw_issuer();
                    size_t next = n;
                    for (size_t i = 0; i < n && next == n; ++i) {
                        if (used[i]) {
                            continue;
                        }
                        auto subject = f.certificates[i].first.raw_subject();
                        if (subject.size() == issuer.size() && std::memcmp(subject.data(), issuer.data(), issuer.size()) == 0) {
                            next = i;
                        }
                    }
                    if (next == n) {
                        break;
                    }
                    out.push_back(f.certificates[next].first);
                    used[next] = true;
                }
                for (size_t i = 0; i < n; ++i) {
                    if (!used[i]) {
                        out.push_back(f.certificates[i].first);
                    }
                }
                return out;
            }
        }
    }

    expected<pkcs12, error> pkcs12::parse(span<const byte> file, span<const byte> password, const options& o) noexcept {
        // the copy the parse views holds a key bag in the clear as the file
        // does: zeroed once the parse is done, which leaves nothing of the
        // result in it (the certificates, the attributes, the key and the
        // secrets are copied out)
        const crypto::detail::ZeroedBytes copy(file);
        return _parse_caught(copy.as_slice(), password, o);
    }

    expected<pkcs12, error> pkcs12::_parse_caught(const slice<const byte>& file, span<const byte> password, const options& o) noexcept {
        try {
            return _parse(file, password, o);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(detail::p12::bad("bytes that do not read"));
        }
    }

    auto pkcs12::encode(const x509::signing_key& key, const x509::chain& chain, span<const byte> password) -> vector<byte> {
        return encode(key, chain, password, options());
    }

    auto pkcs12::certificates() const noexcept -> const x509::chain& {
        return _s->certificates;
    }

    auto pkcs12::friendly_name() const noexcept -> string {
        return _s->friendly_name;
    }

    auto pkcs12::key_kind() const noexcept -> x509::key_kind {
        return _s->key ? _s->key->kind : x509::key_kind::none;
    }

    namespace {
        // A use of a file's secrets (DESIGN 1035): the key read under it
        using FileUse = detail::KeyUse<detail::Pkcs12State>;

        [[noreturn]] SGCL_NOINLINE void closed_file(const char* who) {
            throw logic_error(std::string("sgcl::crypto::pkcs12::") + who + ": the file is closed");
        }
    }

    // The gate entered through nonnull first, its dying test before
    // anything of the state is read; key and secrets read only under the
    // open use (DESIGN 1035 round 3; RULES 3.8)
    auto pkcs12::signing_key() const -> x509::signing_key {
        auto& s = *sgcl::detail::nonnull(_s);
        const FileUse use(s);
        if (!use) {
            closed_file("signing_key");
        }
        if (!s.key) {
            throw logic_error("sgcl::crypto::pkcs12: the file holds no private key");
        }
        // the view of the typed key, taken while it is there, bound to the
        // state: every use of the signing_key enters the gate (SignerUse)
        return x509::detail::SignerAccess::of_file(s.key->signer(), _s);
    }

    auto pkcs12::key_pkcs8() const -> secret_bytes {
        auto r = detail::pkcs8_of(*this);
        if (!r) {
            if (r.error().code() == errc::closed) {
                closed_file("key_pkcs8");
            }
            throw logic_error("sgcl::crypto::pkcs12: the file holds no private key");
        }
        return std::move(*r);
    }

    expected<secret_bytes, error> detail::pkcs8_of(const pkcs12& file) noexcept {
        auto& s = *sgcl::detail::nonnull(Pkcs12Access::state(file));
        const FileUse use(s);
        if (!use) {
            return unexpected(error(errc::closed, string("sgcl::crypto::pkcs12: the file is closed")));
        }
        if (!s.key) {
            return unexpected(error(errc::malformed, string("sgcl::crypto::pkcs12: the file holds no private key")));
        }
        return s.key->pkcs8.clone();
    }

    bool detail::decrypted_unauthenticated(const pkcs12& file) noexcept {
        const auto& s = *sgcl::detail::nonnull(Pkcs12Access::state(file));
        return !s.mac_verified && s.decrypted;
    }

    error detail::unauthenticated_key_error() noexcept {
        return p12::limits_of(pkcs12::options()).authentication();
    }

    void pkcs12::close() noexcept {
        detail::close_keys(*sgcl::detail::nonnull(_s));
    }

    expected<pkcs12, error> pkcs12::_parse(const slice<const byte>& file, span<const byte> password, const options& o) {
        using namespace detail::p12;
        // the definite forms of the parts in BER, each declared before the
        // elements that view it: zeroed after them, on every way out
        crypto::detail::ZeroedBytes pfx_definite;
        crypto::detail::ZeroedBytes safe_definite;
        auto pfx_r = parse_ber(file, pfx_definite);
        if (!pfx_r) {
            return unexpected(bad("bytes that are not BER"));
        }
        const asn1 pfx = *pfx_r;
        if (!pfx.is(asn1::type::sequence) || pfx.size() < 2 || pfx.size() > 3 || pfx[0].as_int() != optional<int64_t>(3)) {
            return unexpected(bad("not a PFX of version 3"));
        }
        const asn1 auth = pfx[1];
        if (!auth.is(asn1::type::sequence) || auth.size() != 2 || !auth[1].is_context(0) || auth[1].size() != 1) {
            return unexpected(bad("the authSafe does not read"));
        }
        if (auth[0].as_oid() != optional<oid>(data)) {
            return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: an authSafe that is not data (the public-key integrity mode)")));
        }
        auto auth_bytes = auth[1][0].as_bytes();
        if (!auth_bytes || !auth[1][0].is(asn1::type::octet_string)) {
            return unexpected(bad("the authSafe's content is not an OCTET STRING"));
        }
        // the MAC, over the authSafe's content; a file without one has
        // nothing that binds its bags to the password: refused unless asked
        pbe::Limits limits = limits_of(o);
        if (pfx.size() == 2 && !o.allow_no_mac) {
            return unexpected(error(errc::authentication, string("sgcl::crypto::pkcs12: the file has no MAC (options::allow_no_mac reads one)")));
        }
        if (pfx.size() == 3) {
            const asn1 mac = pfx[2];
            if (!mac.is(asn1::type::sequence) || mac.size() < 2 || mac.size() > 3 || !mac[0].is(asn1::type::sequence) || mac[0].size() != 2 ||
                !mac[0][0].is(asn1::type::sequence) || mac[0][0].size() < 1) {
                return unexpected(bad("the MacData does not read"));
            }
            auto digest_alg = mac[0][0][0].as_oid();
            auto given = mac[0][1].as_bytes();
            auto salt = mac[1].as_bytes();
            int64_t iterations = 1;
            if (mac.size() == 3) {
                auto it = mac[2].as_int();
                if (!it || *it < 1) {
                    return unexpected(bad("the MAC's iteration count does not read"));
                }
                iterations = *it;
            }
            if (!digest_alg || !given || !salt) {
                return unexpected(bad("the MacData does not read"));
            }
            bool verified = false;
            if (*digest_alg == pbmac1) {
                // RFC 9579: PBKDF2 of the password (UTF-8) keys an HMAC; the
                // MacData's salt and count are not used
                const asn1 params = mac[0][0].size() == 2 ? mac[0][0][1] : asn1();
                if (!params.is(asn1::type::sequence) || params.size() != 2) {
                    return unexpected(bad("PBMAC1's parameters do not read"));
                }
                auto scheme = params[1].is(asn1::type::sequence) && params[1].size() >= 1 ? params[1][0].as_oid() : nullopt;
                auto h = scheme ? digest_of(*scheme) : nullopt;
                if (!h || *scheme == d_sha1 || *scheme == d_sha256 || *scheme == d_sha224 || *scheme == d_sha384 || *scheme == d_sha512) {
                    return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: a PBMAC1 scheme the module does not have")));
                }
                auto key = pbe::derive_key(params[0], password, 0, limits);
                if (!key) {
                    return unexpected(key.error());
                }
                auto tag = hmac_of(*h, key->as_span(), *auth_bytes);
                verified = tag.size() == given->size() && constant_time::equal(tag.as_span(), *given);
            } else {
                if (*digest_alg == d_md5) {
                    return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: an MD5 MAC the module does not read (openssl pkcs12 converts the file)")));
                }
                auto h = digest_of(*digest_alg);
                if (!h || *digest_alg != (*h == hash_id::sha1 ? d_sha1 : *h == hash_id::sha224 ? d_sha224 : *h == hash_id::sha256 ? d_sha256 : *h == hash_id::sha384 ? d_sha384 : d_sha512)) {
                    return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: a MAC digest the module does not have: ") + digest_alg->to_string()));
                }
                if (uint64_t(iterations) > UINT32_MAX) {
                    return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: more iterations than options::max_iterations")));
                }
                // an empty password: the BMPString's two zero bytes (RFC 7292),
                // then no bytes (OpenSSL's `-passout pass:`), each a derivation
                const int forms = password.empty() ? 2 : 1;
                for (int form = 0; form < forms && !verified; ++form) {
                    if (auto r = limits.take(uint64_t(iterations)); !r) {
                        return unexpected(r.error());
                    }
                    auto bmp = form == 0 ? pbe::bmp_password(password) : secret_bytes();
                    auto key = pbe::pkcs12_kdf(*h, 3, bmp.as_span(), *salt, uint32_t(iterations), digest_size(*h));
                    auto tag = hmac_of(*h, key.as_span(), *auth_bytes);
                    verified = tag.size() == given->size() && constant_time::equal(tag.as_span(), *given);
                    if (verified && password.empty()) {
                        limits.empty_form = form + 1;
                    }
                }
            }
            if (!verified) {
                return unexpected(error(errc::authentication, string("sgcl::crypto::pkcs12: the MAC does not verify (a wrong password?)")));
            }
            // the password is the file's: a key bag whose padding reads and
            // whose plaintext does not is the file's fault (errc::malformed)
            limits.verified = true;
        }
        auto safe_r = parse_ber(*auth_bytes, safe_definite);
        if (!safe_r || !safe_r->is(asn1::type::sequence)) {
            return unexpected(bad("the AuthenticatedSafe does not read"));
        }
        Found f;
        for (const asn1 ci : *safe_r) {
            if (!ci.is(asn1::type::sequence) || ci.size() != 2 || !ci[1].is_context(0) || ci[1].size() != 1) {
                return unexpected(bad("a ContentInfo that does not read"));
            }
            auto type = ci[0].as_oid();
            if (type == optional<oid>(data)) {
                auto content = ci[1][0].as_bytes();
                if (!content) {
                    return unexpected(bad("a data ContentInfo that does not read"));
                }
                crypto::detail::ZeroedBytes definite;
                auto safe = parse_ber(*content, definite);
                if (!safe) {
                    return unexpected(bad("SafeContents that do not read"));
                }
                if (auto r = read_bags(*safe, password, limits, f); !r) {
                    return unexpected(r.error());
                }
            } else if (type == optional<oid>(encrypted_data)) {
                const asn1 ed = ci[1][0];
                if (!ed.is(asn1::type::sequence) || ed.size() < 2 || !ed[1].is(asn1::type::sequence) || ed[1].size() != 3) {
                    return unexpected(bad("an EncryptedData that does not read"));
                }
                const asn1 eci = ed[1];
                auto ct = eci[2].is_context(0) ? eci[2].as_bytes() : nullopt;
                if (!ct) {
                    return unexpected(bad("an EncryptedContentInfo without its content"));
                }
                auto plain = pbe::decrypt(eci[1], *ct, password, limits);
                if (!plain) {
                    return unexpected(plain.error());
                }
                f.decrypted = true;   // its certificates are plaintext no MAC may have authenticated (review R1)
                // certificates mostly; a key bag here is read from the
                // decrypted bytes where they lie (DER), or from their definite
                // form (BER), and copied to plain memory
                const crypto::detail::ZeroedBytes copy(plain->as_span());
                crypto::detail::ZeroedBytes definite;
                auto safe = parse_ber(copy.as_slice(), definite);
                // every failure in the decrypted part: as it is under a MAC
                // that verified, the padding's own answer without one (RULES
                // 14.32)
                if (!safe) {
                    return unexpected(limits.not_plaintext("decrypted SafeContents that do not read"));
                }
                if (auto r = read_bags(*safe, password, limits, f); !r) {
                    return unexpected(limits.of_plaintext(r.error()));
                }
            } else {
                return unexpected(error(errc::unsupported, string("sgcl::crypto::pkcs12: a ContentInfo of a type the module does not read (enveloped data)")));
            }
        }
        auto s = make_tracked<detail::Pkcs12State>();
        s->certificates = order(f);
        s->friendly_name = f.key_attributes.friendly_name;
        if (s->friendly_name.empty()) {
            for (const auto& c : f.certificates) {
                const auto x = c.first.raw();
                const auto y = s->certificates.empty() ? slice<const byte>() : s->certificates[0].raw();
                if (!y.empty() && x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size()) == 0) {
                    s->friendly_name = c.second.friendly_name;
                }
            }
        }
        s->key = std::move(f.key);
        s->secrets = std::move(f.secrets);
        s->mac_verified = limits.verified;   // set only after a MAC that verified
        s->decrypted = f.decrypted;
        return pkcs12(std::move(s));
    }

    vector<byte> pkcs12::encode(const x509::signing_key& key, const x509::chain& chain, span<const byte> password, const options& o) {
        using namespace detail::p12;
        if (o.iterations == 0) {
            throw std::invalid_argument("sgcl::crypto::pkcs12::encode: iterations of 0");
        }
        if (key.kind() == x509::key_kind::none) {
            throw std::invalid_argument("sgcl::crypto::pkcs12::encode: no key");
        }
        // a pkcs12 file's key held open against its close(), before anything
        // reads it: no error channel, std::logic_error (DESIGN 1035 round 3)
        const x509::detail::SignerUse use(key);
        if (!use) {
            throw logic_error(std::string(x509::detail::SignerUse::closed().message().as_string_view()));
        }
        if (!chain.empty()) {
            auto spki = key.public_key_der();
            auto leaf = chain[0].raw_subject_public_key_info();
            if (spki.size() != leaf.size() || std::memcmp(spki.data(), leaf.data(), spki.size()) != 0) {
                throw std::invalid_argument("sgcl::crypto::pkcs12::encode: the leaf is not the key's certificate");
            }
        }
        // the leaf and the key tied by a localKeyId, the SHA-1 of the leaf as OpenSSL makes it
        vector<asn1> attrs;
        if (!chain.empty()) {
            auto id = crypto::sha1::of(chain[0].raw());
            attrs.push_back(asn1::sequence({asn1::object_identifier(local_key_id), asn1::set_of({asn1::octet_string(vector<byte>(id.data(), id.data() + id.size()))})}));
        }
        if (!o.friendly_name.empty()) {
            attrs.push_back(asn1::sequence({asn1::object_identifier(detail::p12::friendly_name), asn1::set_of({asn1::bmp_string(o.friendly_name)})}));
        }
        const asn1 attr_set = attrs.empty() ? asn1() : asn1::set_of(attrs);
        // the certificates, encrypted
        vector<asn1> cert_bags;
        for (size_t i = 0; i < chain.size(); ++i) {
            cert_bags.push_back(asn1::sequence({asn1::object_identifier(cert_bag),
                                                asn1::explicit_tag(0, asn1::sequence({asn1::object_identifier(x509_certificate),
                                                                                      asn1::explicit_tag(0, asn1::octet_string(chain[i].raw()))})),
                                                i == 0 ? attr_set : asn1()}));
        }
        vector<asn1> contents;
        if (!cert_bags.empty()) {
            const asn1 certs = asn1::sequence(cert_bags);
            auto [alg, ct] = pbes2_encrypt(certs.bytes(), password, o.iterations);
            contents.push_back(asn1::sequence(
                {asn1::object_identifier(encrypted_data),
                 asn1::explicit_tag(0, asn1::sequence({asn1::integer(0), asn1::sequence({asn1::object_identifier(data), alg, asn1::implicit_tag(0, asn1::octet_string(ct))})}))}));
        }
        // the key, shrouded
        {
            auto pkcs8 = x509::detail::SignerAccess::pkcs8(use);
            auto [alg, ct] = pbes2_encrypt(pkcs8.as_span(), password, o.iterations);
            const asn1 bag = asn1::sequence({asn1::object_identifier(shrouded_key_bag), asn1::explicit_tag(0, asn1::sequence({alg, asn1::octet_string(ct)})), attr_set});
            contents.push_back(asn1::sequence({asn1::object_identifier(data), asn1::explicit_tag(0, asn1::octet_string(asn1::sequence({bag}).bytes()))}));
        }
        const asn1 auth_safe = asn1::sequence(contents);
        const auto auth_bytes = auth_safe.bytes();
        // the MAC: HMAC-SHA-256 under the key of Appendix B (id 3)
        auto salt = random::bytes(8);
        auto bmp = bmp_password(password);
        auto mac_key = pbe::pkcs12_kdf(hash_id::sha256, 3, bmp.as_span(), salt.as_span(), o.iterations, 32);
        auto tag = hmac<crypto::sha256>::of(auth_bytes, mac_key.as_span());
        const asn1 pfx = asn1::sequence(
            {asn1::integer(3), asn1::sequence({asn1::object_identifier(data), asn1::explicit_tag(0, asn1::octet_string(auth_bytes))}),
             asn1::sequence({asn1::sequence({asn1::sequence({asn1::object_identifier(d_sha256), asn1::null()}), asn1::octet_string(vector<byte>(tag.data(), tag.data() + tag.size()))}),
                             asn1::octet_string(salt.as_slice()), asn1::integer(o.iterations)})});
        auto b = pfx.bytes();
        return vector<byte>(b.data(), b.data() + b.size());
    }
}

namespace sgcl::inline v1::crypto {
    namespace {
        const detail::p12::Secret& secret_at(const detail::Pkcs12State& s, size_t i) {
            if (i >= s.secrets.size()) {
                throw std::out_of_range("sgcl::crypto::pkcs12: a secret past secret_count()");
            }
            return s.secrets[i];
        }

        // DER's length octets of n, appended
        void put_length(std::vector<uint8_t>& out, size_t n) {
            if (n < 0x80) {
                out.push_back(uint8_t(n));
                return;
            }
            uint8_t b[8];
            int k = 0;
            for (size_t v = n; v; v >>= 8) {
                b[k++] = uint8_t(v);
            }
            out.push_back(uint8_t(0x80 | k));
            while (k) {
                out.push_back(b[--k]);
            }
        }

        size_t length_size(size_t n) noexcept {
            size_t k = 1;
            if (n >= 0x80) {
                for (size_t v = n; v; v >>= 8) {
                    ++k;
                }
            }
            return k;
        }

        // A PrivateKeyInfo { 0, { algorithm }, OCTET STRING value } written
        // straight into plain memory: the value is a secret
        secret_bytes pki_of(const std::vector<unsigned char>& oid_content, span<const byte> value) {
            std::vector<uint8_t> alg;
            alg.push_back(0x06);
            put_length(alg, oid_content.size());
            alg.insert(alg.end(), oid_content.begin(), oid_content.end());
            std::vector<uint8_t> alg_seq{0x30};
            put_length(alg_seq, alg.size());
            alg_seq.insert(alg_seq.end(), alg.begin(), alg.end());
            const size_t octets = 1 + length_size(value.size()) + value.size();
            const size_t body = 3 + alg_seq.size() + octets;
            secret_bytes out(1 + length_size(body) + body);
            auto* o = reinterpret_cast<uint8_t*>(out.as_span().data());
            std::vector<uint8_t> head{0x30};
            put_length(head, body);
            head.insert(head.end(), {0x02, 0x01, 0x00});
            head.insert(head.end(), alg_seq.begin(), alg_seq.end());
            head.push_back(0x04);
            put_length(head, value.size());
            sgcl::detail::copy_bytes(o, head.data(), head.size());
            if (!value.empty()) {
                sgcl::detail::copy_bytes(o + head.size(), value.data(), value.size());
            }
            return out;
        }
    }

    size_t pkcs12::secret_count() const noexcept {
        return _s->secrets.size();
    }

    string pkcs12::secret_name(size_t i) const {
        return string(secret_at(*_s, i).name);
    }

    string pkcs12::secret_algorithm(size_t i) const {
        return string(secret_at(*_s, i).algorithm);
    }

    secret_bytes pkcs12::secret(size_t i) const {
        auto& s = *sgcl::detail::nonnull(_s);
        const FileUse use(s);   // the gate first: the secrets read only under it (DESIGN 1035 round 3)
        if (!use) {
            closed_file("secret");
        }
        return secret_at(s, i).value.clone();
    }

    optional<secret_bytes> pkcs12::secret(string_view name) const {
        auto& s = *sgcl::detail::nonnull(_s);
        const FileUse use(s);
        if (!use) {
            closed_file("secret");
        }
        for (const auto& e : s.secrets) {
            if (e.name == name) {
                return e.value.clone();
            }
        }
        return nullopt;
    }

    vector<byte> pkcs12::encode_secrets(span<const secret_entry> secrets, span<const byte> password) {
        return encode_secrets(secrets, password, options());
    }

    vector<byte> pkcs12::encode_secrets(span<const secret_entry> secrets, span<const byte> password, const options& o) {
        using namespace detail::p12;
        if (secrets.empty()) {
            throw std::invalid_argument("sgcl::crypto::pkcs12::encode_secrets: no secret");
        }
        if (o.iterations == 0) {
            throw std::invalid_argument("sgcl::crypto::pkcs12::encode_secrets: iterations of 0");
        }
        pkcs8::options po;
        po.iterations = o.iterations;
        vector<asn1> bags;
        for (size_t i = 0; i < secrets.size(); ++i) {
            const auto& e = secrets[i];
            std::vector<unsigned char> oid_content;
            if (!x509::detail::oid_der(e.algorithm.as_string_view(), oid_content)) {
                throw std::invalid_argument("sgcl::crypto::pkcs12::encode_secrets: an algorithm that is not an OID");
            }
            auto pki = pki_of(oid_content, e.value);
            auto [alg, ct] = detail::pbe::encrypt(pki.as_span(), password, po);
            const asn1 epki = asn1::sequence({alg, asn1::octet_string(ct)});
            // the localKeyID: the SHA-1 of the alias and the entry's place, one per entry
            sha1 h;
            h.update(e.name);
            const uint64_t place = i;
            h.update(span<const byte>(reinterpret_cast<const byte*>(&place), sizeof place));
            auto id = h.digest();
            vector<asn1> attrs;
            if (!e.name.empty()) {
                attrs.push_back(asn1::sequence({asn1::object_identifier(detail::p12::friendly_name), asn1::set_of({asn1::bmp_string(e.name)})}));
            }
            attrs.push_back(asn1::sequence({asn1::object_identifier(local_key_id), asn1::set_of({asn1::octet_string(vector<byte>(id.data(), id.data() + id.size()))})}));
            bags.push_back(asn1::sequence({asn1::object_identifier(secret_bag),
                                           asn1::explicit_tag(0, asn1::sequence({asn1::object_identifier(shrouded_key_bag),
                                                                                 asn1::explicit_tag(0, asn1::octet_string(epki.bytes()))})),
                                           asn1::set_of(attrs)}));
        }
        const asn1 auth_safe = asn1::sequence({asn1::sequence({asn1::object_identifier(data), asn1::explicit_tag(0, asn1::octet_string(asn1::sequence(bags).bytes()))})});
        const auto auth_bytes = auth_safe.bytes();
        auto salt = random::bytes(20);
        auto bmp = bmp_password(password);
        auto mac_key = detail::pbe::pkcs12_kdf(hash_id::sha256, 3, bmp.as_span(), salt.as_span(), o.iterations, 32);
        auto tag = hmac<crypto::sha256>::of(auth_bytes, mac_key.as_span());
        const asn1 pfx = asn1::sequence(
            {asn1::integer(3), asn1::sequence({asn1::object_identifier(data), asn1::explicit_tag(0, asn1::octet_string(auth_bytes))}),
             asn1::sequence({asn1::sequence({asn1::sequence({asn1::object_identifier(d_sha256), asn1::null()}), asn1::octet_string(vector<byte>(tag.data(), tag.data() + tag.size()))}),
                             asn1::octet_string(salt.as_slice()), asn1::integer(o.iterations)})});
        auto b = pfx.bytes();
        return vector<byte>(b.data(), b.data() + b.size());
    }
}

namespace sgcl::inline v1::crypto::x509::detail {
    // A use of a pkcs12 file's key through its signing_key: the file's gate
    // (DESIGN 1035)
    unsigned SignerUse::_enter(const signing_key& k) noexcept {
        auto& s = *sgcl::detail::nonnull(k._file);   // the gate answers the dying test (RULES 3.8)
        return s.gate.enter([&s]() noexcept { s.wipe(); });
    }

    void SignerUse::_leave(const signing_key& k, unsigned stripe) noexcept {
        auto& s = *sgcl::detail::nonnull(k._file);
        s.gate.leave(stripe, [&s]() noexcept { s.wipe(); });
    }
}
