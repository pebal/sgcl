//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of the keys' part of sgcl/crypto/jose.h, formerly detail/jose_key.h (DESIGN 570: the compiled library; tools/move_bodies.py; DESIGN 1036)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/detail/jose_text.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/kind_values.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail {
    std::string_view jose_name(algorithm a) {
        for (const auto& n : AlgNames) {
            if (n.alg == a) {
                return n.name;
            }
        }
        throw invalid_argument("sgcl::crypto::jose: an algorithm of no value of its enumeration");
    }

    std::string_view jose_name(encryption e) {
        for (const auto& n : EncNames) {
            if (n.enc == e) {
                return n.name;
            }
        }
        throw invalid_argument("sgcl::crypto::jose: an encryption of no value of its enumeration");
    }

    optional<algorithm> jose_alg(std::string_view s) noexcept {
        for (const auto& n : AlgNames) {
            if (n.name == s) {
                return n.alg;
            }
        }
        return nullopt;
    }

    optional<encryption> jose_enc(std::string_view s) noexcept {
        for (const auto& n : EncNames) {
            if (n.name == s) {
                return n.enc;
            }
        }
        return nullopt;
    }

    bool rsa_roca(const vector<byte>& n, size_t bits) noexcept {
        const uint32_t limit = bits >= 1984 && bits <= 3936 ? 701 : bits >= 3968 && bits <= 4096 ? 1427 : 0;
        if (limit == 0) {
            return false;
        }
        const auto& [table, count] = RocaPrimes;
        for (size_t i = 0; i < count; ++i) {
            const uint32_t p = table[i].p;
            if (p > limit) {
                continue;
            }
            // n mod p, four bytes at a time
            uint64_t r = 0;
            size_t k = 0;
            const size_t head = n.size() % 4;
            for (; k < head; ++k) {
                r = (r << 8 | uint64_t(n[k])) % p;
            }
            for (; k < n.size(); k += 4) {
                const uint64_t w = uint64_t(n[k]) << 24 | uint64_t(n[k + 1]) << 16 | uint64_t(n[k + 2]) << 8 | uint64_t(n[k + 3]);
                r = (r << 32 | w) % p;
            }
            // r^order mod p
            uint64_t acc = 1;
            uint64_t base = r;
            for (uint32_t e = table[i].order; e != 0; e >>= 1) {
                if (e & 1) {
                    acc = acc * base % p;
                }
                base = base * base % p;
            }
            if (r == 0 || acc != 1) {
                return false;
            }
        }
        return true;
    }

    void JoseKey::check_rsa() {
        optional<rsa::public_key> tmp;
        if (auto p = rsa_public(tmp)) {
            roca = rsa_roca(p->modulus(), p->bits());
        }
    }

    auto JoseKey::type() const noexcept -> key_type {
        switch (k.index()) {
            case 1: return key_type::oct;
            case 2:
            case 3:
            case 4:
            case 5:
            case 12:
            case 13: return key_type::ec;
            case 6:
            case 7: return key_type::rsa;
            default: return key_type::okp;
        }
    }

    auto JoseKey::crv() const noexcept -> std::string_view {
        switch (k.index()) {
            case 2:
            case 3: return "P-256";
            case 4:
            case 5: return "P-384";
            case 12:
            case 13: return "P-521";
            case 8:
            case 9: return "Ed25519";
            case 10:
            case 11: return "X25519";
            case 14:
            case 15: return "Ed448";
            case 16:
            case 17: return "X448";
            default: return {};
        }
    }

    auto JoseKey::rsa_public(optional<rsa::public_key>& tmp) const -> const rsa::public_key* {
        if (auto p = get<rsa::public_key>()) {
            return p;
        }
        if (auto s = get<rsa::private_key>()) {
            tmp.emplace(s->public_key());
            return &*tmp;
        }
        return nullptr;
    }

    auto JoseKey::public_half() const -> std::unique_ptr<JoseKey> {
        auto out = std::make_unique<JoseKey>();
        out->roca = roca;
        switch (k.index()) {
            case 2: out->k.emplace<p256::public_key>(std::get<2>(k).public_key()); break;
            case 3: out->k.emplace<p256::public_key>(std::get<3>(k)); break;
            case 4: out->k.emplace<p384::public_key>(std::get<4>(k).public_key()); break;
            case 5: out->k.emplace<p384::public_key>(std::get<5>(k)); break;
            case 6: out->k.emplace<rsa::public_key>(std::get<6>(k).public_key()); break;
            case 7: out->k.emplace<rsa::public_key>(std::get<7>(k)); break;
            case 8: out->k.emplace<ed25519::public_key>(std::get<8>(k).public_key()); break;
            case 9: out->k.emplace<ed25519::public_key>(std::get<9>(k)); break;
            case 10: out->k.emplace<x25519::public_key>(std::get<10>(k).public_key()); break;
            case 11: out->k.emplace<x25519::public_key>(std::get<11>(k)); break;
            case 12: out->k.emplace<p521::public_key>(std::get<12>(k).public_key()); break;
            case 13: out->k.emplace<p521::public_key>(std::get<13>(k)); break;
            case 14: out->k.emplace<ed448::public_key>(std::get<14>(k).public_key()); break;
            case 15: out->k.emplace<ed448::public_key>(std::get<15>(k)); break;
            case 16: out->k.emplace<x448::public_key>(std::get<16>(k).public_key()); break;
            case 17: out->k.emplace<x448::public_key>(std::get<17>(k)); break;
            default: throw logic_error("sgcl::crypto::jose::jwk: a symmetric key has no public half");
        }
        return out;
    }

    std::string jwk_key_members(const JoseKey& key) {
        std::string s = "\"kty\":\"";
        auto put_b64 = [&](span<const byte> b) {
            s.append(b64url(b).as_string_view());
        };
        auto ec = [&](std::string_view crv, const auto& point, size_t n) {
            s += "EC\",\"crv\":\"";
            s += crv;
            s += "\",\"x\":\"";
            put_b64(span<const byte>(point.data() + 1, n));
            s += "\",\"y\":\"";
            put_b64(span<const byte>(point.data() + 1 + n, n));
            s += '"';
        };
        switch (key.k.index()) {
            case 1: s += "oct\""; break;
            case 2: ec("P-256", std::get<2>(key.k).public_key().bytes(), 32); break;
            case 3: ec("P-256", std::get<3>(key.k).bytes(), 32); break;
            case 4: ec("P-384", std::get<4>(key.k).public_key().bytes(), 48); break;
            case 5: ec("P-384", std::get<5>(key.k).bytes(), 48); break;
            case 12: ec("P-521", std::get<12>(key.k).public_key().bytes(), 66); break;
            case 13: ec("P-521", std::get<13>(key.k).bytes(), 66); break;
            case 6:
            case 7: {
                optional<rsa::public_key> tmp;
                auto p = key.rsa_public(tmp);
                auto n = p->modulus();
                uint64_t e = p->exponent();
                unsigned char eb[8];
                size_t m = 0;
                for (int i = 7; i >= 0; --i) {
                    unsigned char b = static_cast<unsigned char>(e >> (8 * i));
                    if (m || b) {
                        eb[m++] = b;
                    }
                }
                s += "RSA\",\"n\":\"";
                size_t skip = 0;
                while (skip + 1 < n.size() && n[skip] == byte(0)) {
                    ++skip;
                }
                put_b64(span<const byte>(n.data() + skip, n.size() - skip));
                s += "\",\"e\":\"";
                put_b64(span<const byte>(reinterpret_cast<const byte*>(eb), m));
                s += '"';
                break;
            }
            case 8:
            case 9:
            case 10:
            case 11:
            case 14:
            case 15:
            case 16:
            case 17: {
                s += "OKP\",\"crv\":\"";
                s += key.crv();
                // rules-lint: ok no secret: s takes the public members alone (kty, crv, x, y, n, e: public_key().bytes() and a public key's own);
                // the private members go only through jwk_private_members into a SecretText (secret_bytes storage)
                s += "\",\"x\":\"";
                switch (key.k.index()) {
                    case 8: put_b64(std::get<8>(key.k).public_key().bytes()); break;
                    case 9: put_b64(std::get<9>(key.k).bytes()); break;
                    case 10: put_b64(std::get<10>(key.k).public_key().bytes()); break;
                    case 11: put_b64(std::get<11>(key.k).bytes()); break;
                    case 14: put_b64(std::get<14>(key.k).public_key().bytes()); break;
                    case 15: put_b64(std::get<15>(key.k).bytes()); break;
                    case 16: put_b64(std::get<16>(key.k).public_key().bytes()); break;
                    default: put_b64(std::get<17>(key.k).bytes()); break;
                }
                s += '"';
                break;
            }
            default: break;
        }
        return s;
    }

    void jwk_private_members(const JoseKey& key, SecretText& out) {
        switch (key.k.index()) {
            case 1:
                out.put(",\"k\":\"");
                out.put_b64(std::get<1>(key.k).as_span());
                out.put("\"");
                break;
            case 2: {
                auto d = std::get<2>(key.k).bytes();
                out.put(",\"d\":\"");
                out.put_b64(d.bytes());
                out.put("\"");
                break;
            }
            case 4: {
                auto d = std::get<4>(key.k).bytes();
                out.put(",\"d\":\"");
                out.put_b64(d.bytes());
                out.put("\"");
                break;
            }
            case 12: {
                auto d = std::get<12>(key.k).bytes();
                out.put(",\"d\":\"");
                out.put_b64(d.bytes());
                out.put("\"");
                break;
            }
            case 6: {
                auto der = std::get<6>(key.k).to_pkcs1_der();
                DerReader in(reinterpret_cast<const unsigned char*>(der.as_span().data()), der.size());
                DerReader seq;
                in.read(der::sequence, seq);
                const unsigned char* p;
                size_t n;
                static constexpr const char* names[9] = {nullptr, nullptr, nullptr, "d", "p", "q", "dp", "dq", "qi"};
                for (int i = 0; i < 9; ++i) {
                    seq.read_unsigned_bytes(p, n);
                    if (names[i]) {
                        out.put(",\"");
                        out.put(names[i]);
                        out.put("\":\"");
                        out.put_b64(span<const byte>(reinterpret_cast<const byte*>(p), n));
                        out.put("\"");
                    }
                }
                break;
            }
            case 8: {
                auto seed = std::get<8>(key.k).seed();
                out.put(",\"d\":\"");
                out.put_b64(seed.bytes());
                out.put("\"");
                break;
            }
            case 10: {
                auto d = std::get<10>(key.k).bytes();
                out.put(",\"d\":\"");
                out.put_b64(d.bytes());
                out.put("\"");
                break;
            }
            case 14: {
                auto seed = std::get<14>(key.k).seed();
                out.put(",\"d\":\"");
                out.put_b64(seed.bytes());
                out.put("\"");
                break;
            }
            case 16: {
                auto d = std::get<16>(key.k).bytes();
                out.put(",\"d\":\"");
                out.put_b64(d.bytes());
                out.put("\"");
                break;
            }
            default: break;
        }
    }

    vector<byte> jwk_thumbprint(const JoseKey& key, hash_id h) {
        SecretText t;
        auto b64 = [&](span<const byte> b) {
            t.put("\"");
            t.put_b64(b);
            t.put("\"");
        };
        auto ec = [&](std::string_view crv, const auto& point, size_t n) {
            t.put("{\"crv\":\"");
            t.put(crv);
            t.put("\",\"kty\":\"EC\",\"x\":");
            b64(span<const byte>(point.data() + 1, n));
            t.put(",\"y\":");
            b64(span<const byte>(point.data() + 1 + n, n));
            t.put("}");
        };
        switch (key.k.index()) {
            case 1:
                t.put("{\"k\":");
                b64(std::get<1>(key.k).as_span());
                t.put(",\"kty\":\"oct\"}");
                break;
            case 2: ec("P-256", std::get<2>(key.k).public_key().bytes(), 32); break;
            case 3: ec("P-256", std::get<3>(key.k).bytes(), 32); break;
            case 4: ec("P-384", std::get<4>(key.k).public_key().bytes(), 48); break;
            case 5: ec("P-384", std::get<5>(key.k).bytes(), 48); break;
            case 12: ec("P-521", std::get<12>(key.k).public_key().bytes(), 66); break;
            case 13: ec("P-521", std::get<13>(key.k).bytes(), 66); break;
            case 6:
            case 7: {
                // the members as jwk_key_members writes them: "n" and "e"
                std::string m = jwk_key_members(key);
                auto n_at = m.find("\"n\":");
                auto e_at = m.find(",\"e\":");
                t.put("{\"e\":");
                t.put(std::string_view(m).substr(e_at + 5));
                t.put(",\"kty\":\"RSA\",\"n\":");
                t.put(std::string_view(m).substr(n_at + 4, e_at - n_at - 4));
                t.put("}");
                break;
            }
            case 8:
            case 9:
            case 10:
            case 11:
            case 14:
            case 15:
            case 16:
            case 17: {
                t.put("{\"crv\":\"");
                t.put(key.crv());
                t.put("\",\"kty\":\"OKP\",\"x\":");
                switch (key.k.index()) {
                    case 8: b64(std::get<8>(key.k).public_key().bytes()); break;
                    case 9: b64(std::get<9>(key.k).bytes()); break;
                    case 10: b64(std::get<10>(key.k).public_key().bytes()); break;
                    case 11: b64(std::get<11>(key.k).bytes()); break;
                    case 14: b64(std::get<14>(key.k).public_key().bytes()); break;
                    case 15: b64(std::get<15>(key.k).bytes()); break;
                    case 16: b64(std::get<16>(key.k).public_key().bytes()); break;
                    default: b64(std::get<17>(key.k).bytes()); break;
                }
                t.put("}");
                break;
            }
            default: break;
        }
        auto text = t.take();
        return digest(h, text.as_span());
    }

    expected<void, error> jwk_rsa_private(JoseKey& key, span<const byte> n, span<const byte> e, span<const byte> d,
                                                 const optional<secret_bytes> (&parts)[5]) noexcept {
        if (n.size() > 2048 || d.size() > 2048 || e.size() > 9) {
            return unexpected(jose_error(errc::unsupported, "JWK: an RSA key past 16384 bits"));
        }
        for (const auto& p : parts) {
            if (p->size() > 2048) {
                return unexpected(jose_error(errc::unsupported, "JWK: an RSA key past 16384 bits"));
            }
        }
        auto w = std::make_unique<DerWriter<2048 * 7 + 64>>();
        auto put = [&](span<const byte> b) {
            static constexpr unsigned char zero = 0;
            if (b.size() == 0) {
                w->put_unsigned(&zero, 1);
            } else {
                w->put_unsigned(reinterpret_cast<const unsigned char*>(b.data()), b.size());
            }
        };
        size_t mark = w->size();
        for (int i = 4; i >= 0; --i) {
            put(parts[i]->as_span());
        }
        put(d);
        put(e);
        put(n);
        static constexpr unsigned char version[] = {der::integer, 0x01, 0x00};
        w->put(version, sizeof version);
        w->wrap(der::sequence, mark);
        auto k = rsa::private_key::from_pkcs1_der(span<const byte>(reinterpret_cast<const byte*>(w->data()), w->size()));
        if (!k) {
            return unexpected(jose_error(k.error().code(), std::string("JWK: ") + std::string(k.error().message().as_string_view())));
        }
        key.k.emplace<rsa::private_key>(std::move(*k));
        return {};
    }

    expected<JwkRead, error> read_jwk(std::string_view text) noexcept {
        std::vector<JsonPlace> places;
        if (!JsonPlaces::read(text, places)) {
            return unexpected(jose_error(errc::malformed, "JWK: not one JSON object"));
        }
        // the public members, as written, to encoding::json; the private ones kept where they lie
        const JsonPlace* priv[7] = {};   // d, p, q, dp, dq, qi, k
        static constexpr std::string_view priv_names[7] = {"d", "p", "q", "dp", "dq", "qi", "k"};
        bool other_primes = false;
        bool any_private = false;
        for (const auto& m : places) {
            if (jwk_private_member(m.key)) {
                any_private = true;
                if (m.key == "oth" || m.key == "r" || m.key == "t") {
                    other_primes = true;
                    continue;
                }
                for (int i = 0; i < 7; ++i) {
                    if (m.key == priv_names[i]) {
                        priv[i] = &m;
                    }
                }
            }
        }
        // a public key's text is read as it is; a private key's public
        // members are copied out of it first
        std::string pub;
        if (any_private) {
            pub = "{";
            for (const auto& m : places) {
                if (jwk_private_member(m.key)) {
                    continue;
                }
                if (pub.size() > 1) {
                    pub += ',';
                }
                pub.append(m.key_text);
                pub += ':';
                pub.append(m.value);
            }
            pub += '}';
        }
        auto params = encoding::json::parse(any_private ? std::string_view(pub) : text);
        if (!params || !params->is_object()) {
            return unexpected(jose_error(errc::malformed, "JWK: a public member that is not JSON"));
        }
        // the members the reader needs, found in one pass over the object;
        // each that is there must be a string, key_ops a list of them
        static constexpr std::string_view known[9] = {"kty", "kid", "use", "alg", "crv", "x", "y", "n", "e"};
        // which of known a name is, -1 for none: by length and a character
        auto known_index = [](std::string_view k) noexcept -> int {
            if (k.size() == 1) {
                return k[0] == 'x' ? 5 : k[0] == 'y' ? 6 : k[0] == 'n' ? 7 : k[0] == 'e' ? 8 : -1;
            }
            if (k.size() == 3) {
                for (int i = 0; i < 5; ++i) {
                    if (k == known[i]) {
                        return i;
                    }
                }
            }
            return -1;
        };
        const encoding::json* found[9] = {};
        for (const auto& m : params->members()) {
            const std::string_view k = m.key.as_string_view();
            if (const int i = known_index(k); i >= 0) {
                if (!m.value.is_string()) {
                    return unexpected(jose_error(errc::malformed, std::string("JWK: ") + std::string(k) + " is not a string"));
                }
                found[i] = &m.value;
            }
            if (k == "key_ops") {
                bool ok = m.value.is_array();
                for (const auto& o : m.value.elements()) {
                    ok &= o.is_string();
                }
                if (!ok) {
                    return unexpected(jose_error(errc::malformed, "JWK: key_ops is not a list of strings"));
                }
            }
        }
        auto str = [&](int i) -> string {
            return found[i] ? encoding::detail::string_or(*found[i]) : string();
        };
        const string kty_text = str(0);
        if (kty_text.empty()) {
            return unexpected(jose_error(errc::malformed, "JWK: no kty"));
        }
        const optional<string> kty = kty_text;
        // a private member: a string of base64url without escapes, into plain memory
        auto secret_of = [&](int i) -> expected<optional<secret_bytes>, error> {
            if (!priv[i]) {
                return optional<secret_bytes>();
            }
            auto inner = JsonPlaces::plain_string(priv[i]->value);
            if (!inner) {
                return unexpected(jose_error(errc::malformed, std::string("JWK: ") + std::string(priv_names[i]) + " is not a base64url string"));
            }
            auto b = b64url_secret(*inner);
            if (!b) {
                return unexpected(jose_error(errc::malformed, std::string("JWK: ") + std::string(priv_names[i]) + " is not base64url"));
            }
            return optional<secret_bytes>(std::move(*b));
        };
        auto pub_bytes = [&](const char* name) -> optional<vector<byte>> {
            for (int i = 5; i < 9; ++i) {
                if (known[i] == name) {
                    if (!found[i]) {
                        return nullopt;
                    }
                    return b64url_bytes(encoding::detail::string_or(*found[i]).as_string_view());
                }
            }
            return nullopt;
        };
        JwkRead out;
        out.key = std::make_unique<JoseKey>();
        auto& key = *out.key;
        const string crv = str(4);
        if ((*kty == "EC" || *kty == "OKP") && crv.empty()) {
            return unexpected(jose_error(errc::malformed, "JWK: an EC or OKP key without crv"));
        }
        auto d = secret_of(0);
        if (!d) {
            return unexpected(d.error());
        }
        if (*kty == "oct") {
            auto k = secret_of(6);
            if (!k) {
                return unexpected(k.error());
            }
            if (!*k) {
                return unexpected(jose_error(errc::malformed, "JWK: an oct key without k"));
            }
            key.k.emplace<secret_bytes>(std::move(**k));
        } else if (*kty == "EC") {
            size_t n = crv == "P-256" ? 32 : crv == "P-384" ? 48 : crv == "P-521" ? 66 : 0;
            if (n == 0) {
                return unexpected(jose_error(errc::unsupported, "JWK: an EC key of a curve the module does not have"));
            }
            auto x = pub_bytes("x");
            auto y = pub_bytes("y");
            if (!x || !y) {
                return unexpected(jose_error(errc::malformed, "JWK: an EC key without base64url x and y"));
            }
            if (x->size() != n || y->size() != n) {
                return unexpected(jose_error(errc::invalid_key, "JWK: x and y are not of the curve's size"));
            }
            unsigned char point[1 + 2 * 66];
            point[0] = 0x04;
            sgcl::detail::copy_bytes(point + 1, x->data(), n);
            sgcl::detail::copy_bytes(point + 1 + n, y->data(), n);
            const span<const byte> pt(reinterpret_cast<const byte*>(point), 1 + 2 * n);
            auto r = n == 32   ? jwk_ec<p256::public_key, p256::private_key>(key, pt, *d, n)
                     : n == 48 ? jwk_ec<p384::public_key, p384::private_key>(key, pt, *d, n)
                               : jwk_ec<p521::public_key, p521::private_key>(key, pt, *d, n);
            if (!r) {
                return unexpected(r.error());
            }
        } else if (*kty == "OKP") {
            // RFC 8037 2: Ed25519 and X25519 of 32 bytes, Ed448 of 57, X448 of 56
            const int curve = crv == "Ed25519" ? 0 : crv == "X25519" ? 1 : crv == "Ed448" ? 2 : crv == "X448" ? 3 : -1;
            if (curve < 0) {
                return unexpected(jose_error(errc::unsupported, "JWK: an OKP key of a curve the module does not have"));
            }
            auto x = pub_bytes("x");
            if (!x) {
                return unexpected(jose_error(errc::malformed, "JWK: an OKP key without base64url x"));
            }
            const size_t size = curve < 2 ? 32 : curve == 2 ? 57 : 56;
            if (x->size() != size || (*d && (*d)->size() != size)) {
                return unexpected(jose_error(errc::invalid_key, "JWK: x or d is not of the curve's size"));
            }
            auto r = curve == 0   ? jwk_okp<ed25519::public_key, ed25519::private_key>(key, x->as_slice(), *d)
                     : curve == 1 ? jwk_okp<x25519::public_key, x25519::private_key>(key, x->as_slice(), *d)
                     : curve == 2 ? jwk_okp<ed448::public_key, ed448::private_key>(key, x->as_slice(), *d)
                                  : jwk_okp<x448::public_key, x448::private_key>(key, x->as_slice(), *d);
            if (!r) {
                return unexpected(r.error());
            }
        } else if (*kty == "RSA") {
            if (other_primes) {
                return unexpected(jose_error(errc::unsupported, "JWK: a multi-prime RSA key"));
            }
            auto n = pub_bytes("n");
            auto e = pub_bytes("e");
            if (!n || !e || n->empty() || e->empty()) {
                return unexpected(jose_error(errc::malformed, "JWK: an RSA key without base64url n and e"));
            }
            size_t ez = 0;
            while (ez < e->size() && (*e)[ez] == byte(0)) {
                ++ez;
            }
            if (e->size() - ez > 8) {
                return unexpected(jose_error(errc::unsupported, "JWK: an RSA exponent past 64 bits"));
            }
            uint64_t ev = 0;
            for (size_t i = ez; i < e->size(); ++i) {
                ev = ev << 8 | uint64_t((*e)[i]);
            }
            if (!*d) {
                for (int i = 1; i < 6; ++i) {
                    if (priv[i]) {
                        return unexpected(jose_error(errc::malformed, "JWK: an RSA key with primes but no d"));
                    }
                }
                auto p = rsa::public_key::from_modulus(n->as_slice(), ev);
                if (!p) {
                    return unexpected(jose_error(p.error().code(), std::string("JWK: ") + std::string(p.error().message().as_string_view())));
                }
                key.k.emplace<rsa::public_key>(std::move(*p));
            } else {
                optional<secret_bytes> parts[5];
                for (int i = 1; i < 6; ++i) {
                    auto s = secret_of(i);
                    if (!s) {
                        return unexpected(s.error());
                    }
                    if (!*s) {
                        return unexpected(jose_error(errc::unsupported, "JWK: an RSA private key without its primes (p, q, dp, dq, qi)"));
                    }
                    parts[i - 1] = std::move(**s);
                }
                auto r = jwk_rsa_private(key, n->as_span(), e->as_span(), (*d)->as_span(), parts);
                if (!r) {
                    return unexpected(r.error());
                }
            }
        } else {
            return unexpected(jose_error(errc::unsupported, "JWK: a kty the module does not have"));
        }
        if (*d && (*kty == "oct")) {
            return unexpected(jose_error(errc::malformed, "JWK: an oct key with d"));
        }
        if (priv[6] && *kty != "oct") {
            return unexpected(jose_error(errc::malformed, "JWK: k in a key that is not oct"));
        }
        out.params = std::move(*params);
        return out;
    }

    const char* jose_misfit(const JoseKey& key, algorithm a, JosePurpose p) {
        const bool priv = p == JosePurpose::sign || p == JosePurpose::decrypt;
        if (priv && !key.is_private()) {
            return "a public key cannot sign or decrypt";
        }
        const size_t i = key.k.index();
        switch (a) {
            case algorithm::hs256:
            case algorithm::hs384:
            case algorithm::hs512: {
                if (i != 1) {
                    return "an HMAC algorithm takes an oct key";
                }
                return std::get<1>(key.k).size() < digest_size(jose_hash(a)) ? "an HMAC key shorter than the digest (RFC 7518 3.2)" : nullptr;
            }
            case algorithm::rs256:
            case algorithm::rs384:
            case algorithm::rs512:
            case algorithm::ps256:
            case algorithm::ps384:
            case algorithm::ps512:
            case algorithm::rsa_oaep:
            case algorithm::rsa_oaep_256:
                if (i != 6 && i != 7) {
                    return "an RSA algorithm takes an RSA key";
                }
                if (key.rsa_bits() < 2048) {
                    return "an RSA key under 2048 bits (RFC 7518 3.3, 4.3)";
                }
                return key.roca ? "an RSA key of the ROCA weakness (CVE-2017-15361)" : nullptr;
            case algorithm::es256: return i == 2 || i == 3 ? nullptr : "ES256 takes a P-256 key";
            case algorithm::es384: return i == 4 || i == 5 ? nullptr : "ES384 takes a P-384 key";
            case algorithm::es512: return i == 12 || i == 13 ? nullptr : "ES512 takes a P-521 key";
            case algorithm::eddsa: return i == 8 || i == 9 || i == 14 || i == 15 ? nullptr : "EdDSA takes an Ed25519 or Ed448 key";
            case algorithm::a128kw:
            case algorithm::a192kw:
            case algorithm::a256kw:
            case algorithm::a128gcmkw:
            case algorithm::a192gcmkw:
            case algorithm::a256gcmkw:
                if (i != 1) {
                    return "an AES key wrap takes an oct key";
                }
                return std::get<1>(key.k).size() != jose_wrap_key_size(a) ? "an AES key wrap key of another size than the algorithm's" : nullptr;
            case algorithm::dir: return i == 1 ? nullptr : "dir takes an oct key";
            case algorithm::ecdh_es:
            case algorithm::ecdh_es_a128kw:
            case algorithm::ecdh_es_a192kw:
            case algorithm::ecdh_es_a256kw:
                return (i >= 2 && i <= 5) || (i >= 10 && i <= 13) || i == 16 || i == 17 ? nullptr : "ECDH-ES takes a P-256, P-384, P-521, X25519 or X448 key";
        }
        return "an algorithm of no value of its enumeration";
    }

    optional<algorithm> jose_default(const JoseKey& key, bool sign) noexcept {
        switch (key.k.index()) {
            case 1: {
                if (sign) {
                    return algorithm::hs256;
                }
                const size_t n = std::get<1>(key.k).size();
                return n == 16 ? algorithm::a128kw : n == 24 ? algorithm::a192kw : n == 32 ? algorithm::a256kw : algorithm::dir;
            }
            case 2:
            case 3: return sign ? algorithm::es256 : algorithm::ecdh_es;
            case 4:
            case 5: return sign ? algorithm::es384 : algorithm::ecdh_es;
            case 12:
            case 13: return sign ? algorithm::es512 : algorithm::ecdh_es;
            case 6:
            case 7: return sign ? algorithm::rs256 : algorithm::rsa_oaep_256;
            case 8:
            case 9:
            case 14:
            case 15: return sign ? optional<algorithm>(algorithm::eddsa) : nullopt;
            case 10:
            case 11:
            case 16:
            case 17: return sign ? nullopt : optional<algorithm>(algorithm::ecdh_es);
            default: return nullopt;
        }
    }

    vector<byte> jose_sign(const JoseKey& key, algorithm a, span<const byte> input) {
        auto bytes_of = [](const auto& arr) {
            return vector<byte>(arr.data(), arr.data() + arr.size());
        };
        switch (a) {
            case algorithm::hs256: return bytes_of(hmac<sha256>::of(input, std::get<1>(key.k).as_span()));
            case algorithm::hs384: return bytes_of(hmac<sha384>::of(input, std::get<1>(key.k).as_span()));
            case algorithm::hs512: return bytes_of(hmac<sha512>::of(input, std::get<1>(key.k).as_span()));
            case algorithm::rs256:
            case algorithm::rs384:
            case algorithm::rs512: return std::get<6>(key.k).sign(jose_hash(a), input);
            case algorithm::ps256:
            case algorithm::ps384:
            case algorithm::ps512: return std::get<6>(key.k).sign_pss(jose_hash(a), input);
            case algorithm::es256: {
                auto d = sha256::of(input);
                return bytes_of(std::get<2>(key.k).sign_digest_raw(span<const byte>(d.data(), d.size())));
            }
            case algorithm::es384: {
                auto d = sha384::of(input);
                return bytes_of(std::get<4>(key.k).sign_digest_raw(span<const byte>(d.data(), d.size())));
            }
            case algorithm::es512: {
                auto d = sha512::of(input);
                return bytes_of(std::get<12>(key.k).sign_digest_raw(span<const byte>(d.data(), d.size())));
            }
            case algorithm::eddsa: return key.k.index() == 14 ? bytes_of(std::get<14>(key.k).sign(input)) : bytes_of(std::get<8>(key.k).sign(input));
            default: throw invalid_argument("sgcl::crypto::jose: not a signature algorithm");
        }
    }

    bool jose_verify(const JoseKey& key, algorithm a, span<const byte> input, span<const byte> sig) noexcept {
        auto mac = [&](auto tag) {
            return sig.size() == tag.size() && constant_time::equal(span<const byte>(tag.data(), tag.size()), sig);
        };
        switch (a) {
            case algorithm::hs256: return mac(hmac<sha256>::of(input, std::get<1>(key.k).as_span()));
            case algorithm::hs384: return mac(hmac<sha384>::of(input, std::get<1>(key.k).as_span()));
            case algorithm::hs512: return mac(hmac<sha512>::of(input, std::get<1>(key.k).as_span()));
            case algorithm::rs256:
            case algorithm::rs384:
            case algorithm::rs512:
            case algorithm::ps256:
            case algorithm::ps384:
            case algorithm::ps512: {
                optional<rsa::public_key> tmp;
                auto p = key.rsa_public(tmp);
                const bool pss = a >= algorithm::ps256;
                const hash_id h = jose_hash(a);
                return visit_hash(h, [&](auto t) {
                    auto d = decltype(t)::type::of(input);
                    const span<const byte> ds(d.data(), d.size());
                    // PSS: the salt as long as the digest (RFC 7518 3.5)
                    return pss ? p->verify_digest_pss(h, ds, sig, d.size()) : p->verify_digest(h, ds, sig);
                });
            }
            case algorithm::es256: {
                auto d = sha256::of(input);
                const span<const byte> ds(d.data(), d.size());
                return key.k.index() == 2 ? std::get<2>(key.k).public_key().verify_digest_raw(ds, sig) : std::get<3>(key.k).verify_digest_raw(ds, sig);
            }
            case algorithm::es384: {
                auto d = sha384::of(input);
                const span<const byte> ds(d.data(), d.size());
                return key.k.index() == 4 ? std::get<4>(key.k).public_key().verify_digest_raw(ds, sig) : std::get<5>(key.k).verify_digest_raw(ds, sig);
            }
            case algorithm::es512: {
                auto d = sha512::of(input);
                const span<const byte> ds(d.data(), d.size());
                return key.k.index() == 12 ? std::get<12>(key.k).public_key().verify_digest_raw(ds, sig) : std::get<13>(key.k).verify_digest_raw(ds, sig);
            }
            case algorithm::eddsa:
                switch (key.k.index()) {
                    case 8: return std::get<8>(key.k).public_key().verify(input, sig);
                    case 9: return std::get<9>(key.k).verify(input, sig);
                    case 14: return std::get<14>(key.k).public_key().verify(input, sig);
                    default: return std::get<15>(key.k).verify(input, sig);
                }
            default: return false;
        }
    }
}

namespace sgcl::inline v1::crypto::detail {
    bool JoseKey::is_private() const noexcept {
        const size_t i = k.index();
        return i == 1 || i == 2 || i == 4 || i == 6 || i == 8 || i == 10 || i == 12 || i == 14 || i == 16;
    }

    size_t JoseKey::rsa_bits() const {
        optional<rsa::public_key> tmp;
        auto p = rsa_public(tmp);
        return p ? p->bits() : 0;
    }
}
