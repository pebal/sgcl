//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/cose.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cose.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/encoding/error.h>
#include <src/encoding/detail/kind_values.h>

#include <cstdint>
#include <cstring>
#include <variant>
#include <vector>

namespace sgcl::inline v1::crypto::cose {
    namespace detail {
    namespace {
        // A CBOR head (RFC 8949 §3.1): the major type and its argument in
        // the shortest form, as the deterministic encoding writes it; the
        // bytes written, at most 9
        size_t put_head(unsigned char* o, unsigned major, uint64_t n) noexcept {
            const auto m = static_cast<unsigned char>(major << 5);
            if (n < 24) {
                o[0] = static_cast<unsigned char>(m | n);
                return 1;
            }
            const unsigned k = n < 0x100 ? 1 : n < 0x10000 ? 2 : n < 0x100000000ull ? 4 : 8;
            o[0] = static_cast<unsigned char>(m | (k == 1 ? 24 : k == 2 ? 25 : k == 4 ? 26 : 27));
            for (unsigned i = 0; i < k; ++i) {
                o[1 + i] = static_cast<unsigned char>(n >> (8 * (k - 1 - i)));
            }
            return 1 + k;
        }

        // The protected header of a COSE_Sign1 this module writes: {1: alg}
        vector<byte> protected_of(algorithm a) {
            return cbor::map({{cbor(1), cbor(number(a))}}).to_bytes(cbor::deterministic);
        }

        // Sig_structure (RFC 9052 §4.4), ["Signature1", protected,
        // external_aad, payload] as the deterministic encoding writes it:
        // the bytes before the payload, and the payload where it lies. A
        // signature over a hash takes the hash of the two; Ed25519, which
        // reads its message twice, the two joined once (the memory survey
        // of 2026-10-11, K3: the payload went into two cbor values and two
        // encodings, 7-8 bytes a payload byte)
        struct ToBeSigned {
            std::vector<unsigned char> head;
            span<const byte> payload;   // the caller's, for the call: a ToBeSigned lives on the stack of a sign or a verify

            ToBeSigned(span<const byte> protected_header, span<const byte> aad, span<const byte> p)
            : payload(p) {
                head.resize(1 + 11 + 9 + protected_header.size() + 9 + aad.size() + 9);
                unsigned char* o = head.data();
                *o++ = 0x84;   // an array of four
                *o++ = 0x6a;   // a text of ten
                std::memcpy(o, "Signature1", 10);
                o += 10;
                o += put_head(o, 2, protected_header.size());
                sgcl::detail::copy_bytes(o, protected_header.data(), protected_header.size());
                o += protected_header.size();
                o += put_head(o, 2, aad.size());
                sgcl::detail::copy_bytes(o, aad.data(), aad.size());
                o += aad.size();
                o += put_head(o, 2, payload.size());
                head.resize(size_t(o - head.data()));
            }

            template<class H>
            auto digest() const noexcept {
                H h;
                h.update(span<const byte>(reinterpret_cast<const byte*>(head.data()), head.size()));
                h.update(payload);
                return h.digest();
            }

            vector<byte> joined() const {
                vector<byte> out;
                sgcl::detail::VectorOverwrite::resize(out, head.size() + payload.size());
                sgcl::detail::copy_bytes(out.data(), head.data(), head.size());
                sgcl::detail::copy_bytes(out.data() + head.size(), payload.data(), payload.size());
                return out;
            }
        };

        // COSE_Sign1 tagged 18: [protected, {}, payload, signature], each
        // part written once into the vector of its exact size
        vector<byte> sign1_of(span<const byte> protected_header, span<const byte> payload, span<const byte> sig) {
            unsigned char heads[3][9];
            const size_t h0 = put_head(heads[0], 2, protected_header.size());
            const size_t h1 = put_head(heads[1], 2, payload.size());
            const size_t h2 = put_head(heads[2], 2, sig.size());
            vector<byte> out;
            sgcl::detail::VectorOverwrite::resize(out, 3 + h0 + protected_header.size() + h1 + payload.size() + h2 + sig.size());
            auto* o = reinterpret_cast<unsigned char*>(out.data());
            *o++ = 0xd2;   // tag 18
            *o++ = 0x84;   // an array of four
            auto put = [&](const unsigned char* p, size_t n) {
                sgcl::detail::copy_bytes(o, p, n);
                o += n;
            };
            put(heads[0], h0);
            put(reinterpret_cast<const unsigned char*>(protected_header.data()), protected_header.size());
            *o++ = 0xa0;   // the unprotected header: an empty map
            put(heads[1], h1);
            put(reinterpret_cast<const unsigned char*>(payload.data()), payload.size());
            put(heads[2], h2);
            put(reinterpret_cast<const unsigned char*>(sig.data()), sig.size());
            return out;
        }

        template<class Sign>
        vector<byte> sign1(span<const byte> payload, algorithm a, span<const byte> aad, Sign&& sign) {
            const auto ph = protected_of(a);
            const ToBeSigned tbs(ph, aad, payload);
            const auto sig = sign(tbs);
            return sign1_of(ph, payload, span<const byte>(sig.data(), sig.size()));
        }

    }

        struct KeyAccess {
            // Whether signature is k's over the Sig_structure: of its
            // digest, or (Ed25519) of its bytes
            static bool verify(const key& k, const ToBeSigned& tbs, span<const byte> signature) {
                switch (k._alg) {
                    case algorithm::es256: return std::get<p256::public_key>(k._key).verify_digest_raw(tbs.digest<sha256>(), signature);
                    case algorithm::es384: return std::get<p384::public_key>(k._key).verify_digest_raw(tbs.digest<sha384>(), signature);
                    case algorithm::es512: return std::get<p521::public_key>(k._key).verify_digest_raw(tbs.digest<sha512>(), signature);
                    case algorithm::eddsa: {
                        if (auto* e4 = std::get_if<ed448::public_key>(&k._key)) {
                            return e4->verify(tbs.joined(), signature);
                        }
                        return std::get<ed25519::public_key>(k._key).verify(tbs.joined(), signature);
                    }
                    case algorithm::rs256: return std::get<rsa::public_key>(k._key).verify_digest(hash_id::sha256, tbs.digest<sha256>(), signature);
                    case algorithm::ps256: return std::get<rsa::public_key>(k._key).verify_digest_pss(hash_id::sha256, tbs.digest<sha256>(), signature, 32);
                }
                return false;
            }
        };

        bool fixed(const std::vector<unsigned char>& v, size_t n, unsigned char* out) {
            if (v.size() != n) {
                return false;
            }
            sgcl::detail::copy_bytes(out, v.data(), n);
            return true;
        }
    }

    expected<key, error> key::parse(span<const byte> bytes) {
        auto c = encoding::cbor::parse(bytes);
        if (!c || !c->is_map()) {
            return unexpected(detail::malformed("cose: a COSE_Key is a CBOR map"));
        }
        return from_cbor(*c);
    }

    expected<key, error> key::from_cbor(const encoding::cbor& c) {
        using encoding::cbor;
        const auto kty = encoding::detail::number_int(c[cbor(1)]);
        const auto alg = encoding::detail::number_int(c[cbor(3)]);
        if (!kty) {
            return unexpected(detail::malformed("cose: a COSE_Key without kty"));
        }
        if (*kty == 2) {
            const auto crv = encoding::detail::number_int(c[cbor(-1)]);
            const auto x = detail::bytes_of(c[cbor(-2)]);
            const auto y = detail::bytes_of(c[cbor(-3)]);
            if (!crv || !x || !y) {
                return unexpected(detail::malformed("cose: an EC2 key without crv, x or y"));
            }
            const size_t n = *crv == 1 ? 32 : *crv == 2 ? 48 : *crv == 3 ? 66 : 0;
            if (n == 0) {
                return unexpected(error(errc::unsupported, string("cose: an EC2 curve the module does not have")));
            }
            const algorithm want = *crv == 1 ? algorithm::es256 : *crv == 2 ? algorithm::es384 : algorithm::es512;
            if (alg && *alg != int64_t(want)) {
                return unexpected(error(errc::unsupported, string("cose: an EC2 key of an algorithm other than its curve's ESxxx")));
            }
            std::vector<unsigned char> point(1 + 2 * n);
            point[0] = 0x04;
            if (!detail::fixed(*x, n, point.data() + 1) || !detail::fixed(*y, n, point.data() + 1 + n)) {
                return unexpected(error(errc::invalid_key, string("cose: an EC2 coordinate of the wrong length")));
            }
            const span<const byte> s(reinterpret_cast<const byte*>(point.data()), point.size());
            if (n == 32) {
                auto k = p256::public_key::from_bytes(s);
                if (!k) {
                    return unexpected(k.error());
                }
                return key(*k);
            }
            if (n == 48) {
                auto k = p384::public_key::from_bytes(s);
                if (!k) {
                    return unexpected(k.error());
                }
                return key(*k);
            }
            auto k = p521::public_key::from_bytes(s);
            if (!k) {
                return unexpected(k.error());
            }
            return key(*k);
        }
        if (*kty == 1) {
            const auto crv = encoding::detail::number_int(c[cbor(-1)]);
            const auto x = detail::bytes_of(c[cbor(-2)]);
            // RFC 9053 §7.2: crv 6 Ed25519 (32 bytes), 7 Ed448 (57 bytes)
            if (!crv || (*crv != 6 && *crv != 7) || !x || x->size() != (*crv == 6 ? 32u : 57u) || (alg && *alg != int64_t(algorithm::eddsa))) {
                return unexpected(error(errc::unsupported, string("cose: an OKP key other than Ed25519 or Ed448 for EdDSA")));
            }
            if (*crv == 7) {
                auto k4 = ed448::public_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(x->data()), 57));
                if (!k4) {
                    return unexpected(k4.error());
                }
                return key(*k4);
            }
            auto k = ed25519::public_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(x->data()), 32));
            if (!k) {
                return unexpected(k.error());
            }
            return key(*k);
        }
        if (*kty == 3) {
            const auto n = detail::bytes_of(c[cbor(-1)]);
            const auto e = detail::bytes_of(c[cbor(-2)]);
            if (!n || !e || e->empty() || e->size() > 8) {
                return unexpected(detail::malformed("cose: an RSA key without n or e"));
            }
            const algorithm a = alg && *alg == int64_t(algorithm::ps256) ? algorithm::ps256 : algorithm::rs256;
            if (alg && *alg != int64_t(algorithm::ps256) && *alg != int64_t(algorithm::rs256)) {
                return unexpected(error(errc::unsupported, string("cose: an RSA key of an algorithm other than RS256 or PS256")));
            }
            uint64_t ev = 0;
            for (unsigned char b : *e) {
                ev = ev << 8 | b;
            }
            auto k = rsa::public_key::from_modulus(span<const byte>(reinterpret_cast<const byte*>(n->data()), n->size()), ev);
            if (!k) {
                return unexpected(k.error());
            }
            return key(*k, a);
        }
        return unexpected(error(errc::unsupported, string("cose: a key type the module does not have")));
    }

    auto key::to_cbor() const -> encoding::cbor {
        using encoding::cbor;
        vector<cbor::member> m;
        if (auto* k256 = std::get_if<p256::public_key>(&_key)) {
            _ec(m, 1, k256->bytes(), 32);
        } else if (auto* k384 = std::get_if<p384::public_key>(&_key)) {
            _ec(m, 2, k384->bytes(), 48);
        } else if (auto* k521 = std::get_if<p521::public_key>(&_key)) {
            _ec(m, 3, k521->bytes(), 66);
        } else if (auto* ked = std::get_if<ed25519::public_key>(&_key)) {
            m.push_back({cbor(1), cbor(1)});
            m.push_back({cbor(3), cbor(detail::number(_alg))});
            m.push_back({cbor(-1), cbor(6)});
            m.push_back({cbor(-2), detail::bstr(ked->bytes().data(), 32)});
        } else if (auto* ked4 = std::get_if<ed448::public_key>(&_key)) {
            m.push_back({cbor(1), cbor(1)});
            m.push_back({cbor(3), cbor(detail::number(_alg))});
            m.push_back({cbor(-1), cbor(7)});
            m.push_back({cbor(-2), detail::bstr(ked4->bytes().data(), 57)});
        } else {
            const auto& k = std::get<rsa::public_key>(_key);
            const auto n = k.modulus();
            unsigned char e[8];
            const uint64_t ev = k.exponent();
            size_t skip = 0;
            for (int i = 0; i < 8; ++i) {
                e[i] = (unsigned char)(ev >> (8 * (7 - i)));
            }
            while (skip < 7 && e[skip] == 0) {
                ++skip;
            }
            m.push_back({cbor(1), cbor(3)});
            m.push_back({cbor(3), cbor(detail::number(_alg))});
            m.push_back({cbor(-1), cbor::bytes(n)});
            m.push_back({cbor(-2), detail::bstr(e + skip, 8 - skip)});
        }
        return cbor::map(m);
    }

    bool key::verify(span<const byte> data, span<const byte> signature) const {
        switch (_alg) {
            case algorithm::es256:
                return std::get<p256::public_key>(_key).verify_digest_raw(sha256::of(data), signature);
            case algorithm::es384:
                return std::get<p384::public_key>(_key).verify_digest_raw(sha384::of(data), signature);
            case algorithm::es512:
                return std::get<p521::public_key>(_key).verify_digest_raw(sha512::of(data), signature);
            case algorithm::eddsa:
                if (auto* e4 = std::get_if<ed448::public_key>(&_key)) {
                    return e4->verify(data, signature);
                }
                return std::get<ed25519::public_key>(_key).verify(data, signature);
            case algorithm::rs256:
                return std::get<rsa::public_key>(_key).verify(hash_id::sha256, data, signature);
            case algorithm::ps256:
                return std::get<rsa::public_key>(_key).verify_pss(hash_id::sha256, data, signature, 32);
        }
        return false;
    }

    bool key::verify_der(span<const byte> data, span<const byte> signature) const {
        switch (_alg) {
            case algorithm::es256:
                return std::get<p256::public_key>(_key).verify_digest(sha256::of(data), signature);
            case algorithm::es384:
                return std::get<p384::public_key>(_key).verify_digest(sha384::of(data), signature);
            case algorithm::es512:
                return std::get<p521::public_key>(_key).verify_digest(sha512::of(data), signature);
            default:
                return verify(data, signature);
        }
    }

    vector<byte> sign1(span<const byte> payload, const rsa::private_key& k, algorithm alg, span<const byte> external_aad) {
        if (alg != algorithm::rs256 && alg != algorithm::ps256) {
            throw invalid_argument("sgcl::crypto::cose::sign1: an RSA key signs RS256 or PS256");
        }
        return detail::sign1(payload, alg, external_aad, [&](const detail::ToBeSigned& m) {
            const auto d = m.digest<sha256>();
            return alg == algorithm::rs256 ? k.sign_digest(hash_id::sha256, d) : k.sign_digest_pss(hash_id::sha256, d);
        });
    }

    expected<vector<byte>, error> verify_sign1(span<const byte> message, const key& k,
                                                                  span<const byte> external_aad) {
        using encoding::cbor;
        auto c = cbor::parse(message);
        if (!c) {
            return unexpected(detail::malformed("cose: a COSE_Sign1 is CBOR"));
        }
        cbor m = *c;
        if (m.is_tag()) {
            if (m.tag() != 18) {
                return unexpected(detail::malformed("cose: a tag other than COSE_Sign1's (18)"));
            }
            m = m.content();
        }
        if (!m.is_array() || m.size() != 4 || !m[0].is_bytes() || !m[1].is_map() || !m[2].is_bytes() || !m[3].is_bytes()) {
            return unexpected(detail::malformed("cose: a COSE_Sign1 is [protected, unprotected, payload, signature]"));
        }
        const auto ph = *encoding::detail::byte_string_of(m[0]);
        auto header = ph.empty() ? expected<cbor, encoding::error>(cbor::map(vector<cbor::member>())) : cbor::parse(ph);
        if (!header || !header->is_map()) {
            return unexpected(detail::malformed("cose: a protected header that is no CBOR map"));
        }
        if (m[1].contains(cbor(2))) {
            return unexpected(detail::malformed("cose: crit (label 2) in the unprotected header, where it must not stand"));
        }
        if (header->contains(cbor(2))) {
            return unexpected(error(errc::unsupported, string("cose: a crit header parameter (label 2): parameters this module does not process")));
        }
        const auto alg = encoding::detail::number_int((*header)[cbor(1)]);
        if (!alg || *alg != detail::number(k.alg())) {
            return unexpected(error(errc::verification, string("cose: the message's algorithm is not the key's")));
        }
        const auto payload = *encoding::detail::byte_string_of(m[2]);
        const detail::ToBeSigned tbs(ph, external_aad, payload);
        if (!detail::KeyAccess::verify(k, tbs, *encoding::detail::byte_string_of(m[3]))) {
            return unexpected(error(errc::verification, string("cose: the signature does not verify")));
        }
        return vector<byte>(payload.begin(), payload.end());
    }
}

namespace sgcl::inline v1::crypto::cose {
    namespace detail {
        optional<std::vector<unsigned char>> bytes_of(const cbor& c) {
            auto b = encoding::detail::byte_string_of(c);
            if (!b) {
                return nullopt;
            }
            return std::vector<unsigned char>(reinterpret_cast<const unsigned char*>(b->data()), reinterpret_cast<const unsigned char*>(b->data()) + b->size());
        }
    }
}

namespace sgcl::inline v1::crypto::cose {
    key::key(const rsa::public_key& k, algorithm alg)
    : _key(k), _alg(alg) {
        if (alg != algorithm::rs256 && alg != algorithm::ps256) {
            throw invalid_argument("sgcl::crypto::cose::key: an RSA key signs RS256 or PS256");
        }
    }
}

namespace sgcl::inline v1::crypto::cose {
    vector<byte> detail::sign1_with(span<const byte> payload, const p256::private_key& k, span<const byte> external_aad) {
        return detail::sign1(payload, algorithm::es256, external_aad, [&](const detail::ToBeSigned& m) { return k.sign_digest_raw(m.digest<sha256>()); });
    }

    vector<byte> detail::sign1_with(span<const byte> payload, const p384::private_key& k, span<const byte> external_aad) {
        return detail::sign1(payload, algorithm::es384, external_aad, [&](const detail::ToBeSigned& m) { return k.sign_digest_raw(m.digest<sha384>()); });
    }

    vector<byte> detail::sign1_with(span<const byte> payload, const p521::private_key& k, span<const byte> external_aad) {
        return detail::sign1(payload, algorithm::es512, external_aad, [&](const detail::ToBeSigned& m) { return k.sign_digest_raw(m.digest<sha512>()); });
    }

    vector<byte> detail::sign1_with(span<const byte> payload, const ed25519::private_key& k, span<const byte> external_aad) {
        return detail::sign1(payload, algorithm::eddsa, external_aad, [&](const detail::ToBeSigned& m) { return k.sign(m.joined()); });
    }

    vector<byte> detail::sign1_with(span<const byte> payload, const ed448::private_key& k, span<const byte> external_aad) {
        return detail::sign1(payload, algorithm::eddsa, external_aad, [&](const detail::ToBeSigned& m) { return k.sign(m.joined()); });
    }
}
