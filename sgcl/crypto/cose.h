//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <variant>
#include <vector>

// COSE (RFC 9052, RFC 9053): CBOR's JOSE, the keys and signatures of
// WebAuthn (a credential's public key is a COSE_Key), of CWT, of the ISO mDL
// and of EUDI wallets. cose::key is a COSE_Key holding one of the module's
// public keys — EC2 on P-256, P-384 and P-521 (ES256, ES384, ES512), OKP
// Ed25519 and Ed448 (EdDSA), RSA (RS256 of RFC 8812, PS256) — read from its CBOR and
// written to it; sign1 and verify_sign1 are COSE_Sign1 (RFC 9052 §4.2).
//
// A signature in COSE's own form: r ‖ s for ECDSA (RFC 9053 §2.1), the 64
// bytes of Ed25519, the 114 of Ed448, PKCS #1 v1.5 or PSS with a salt of the hash's length for
// RSA. (WebAuthn's assertions sign ECDSA in DER: webauthn.h converts.)
namespace sgcl::inline v1::crypto::cose {
    // The algorithms, by their COSE numbers
    enum class algorithm : int32_t {
        es256 = -7,
        eddsa = -8,
        es384 = -35,
        es512 = -36,
        ps256 = -37,
        rs256 = -257
    };

    namespace detail {
        using namespace sgcl::crypto::detail;
        using encoding::cbor;

        inline error malformed(const char* why) {
            return error(errc::malformed, string(why));
        }

        inline cbor bstr(const void* p, size_t n) {
            return cbor::bytes(span<const byte>(static_cast<const byte*>(p), n));
        }

        SGCL_API optional<std::vector<unsigned char>> bytes_of(const cbor& c);

        // A fixed-length field element: the bytes, left-padded to n
        SGCL_API bool fixed(const std::vector<unsigned char>& v, size_t n, unsigned char* out);

        // The COSE number of an algorithm, as a COSE header value
        SGCL_INLINE_HOT int64_t number(algorithm a) noexcept {
            return int64_t(a);
        }

        struct KeyAccess;   // src/crypto/cose.cpp: the key verify_sign1 checks a digest with
    }

    // A COSE_Key with a public key of the module. A value: copied,
    // compared, stored by a relying party as its bytes (to_bytes). Of
    // family::verifier: verify(data, signature) under the key's algorithm
    class key {
    public:
        using families = sgcl::families<family::verifier>;

        // The key of a COSE_Key's CBOR: kty 2 (EC2) with crv 1, 2, 3, kty 1
        // (OKP) with crv 6 (Ed25519) or 7 (Ed448), kty 3 (RSA). errc::malformed for CBOR
        // that is not a COSE_Key, errc::unsupported for a key type, a curve
        // or an algorithm the module does not have, errc::invalid_key for a
        // point off its curve or an RSA key it refuses
        SGCL_API static expected<key, error> parse(span<const byte> bytes);

        SGCL_API static expected<key, error> from_cbor(const encoding::cbor& c);

        // A public key of the module of a kind COSE signs with: ECDSA on
        // P-256 (ES256), P-384 (ES384) or P-521 (ES512), Ed25519 and Ed448
        // (EdDSA), RSA (RS256; key(k, alg) for PS256); a key of another kind
        // does not compile (the closed list asked before the family, as a
        // converting constructor's constraint is: DESIGN 744 point 1, 788)
        template<class K>
        requires sgcl::detail::OneOf<K, p256::public_key, p384::public_key, p521::public_key, ed25519::public_key, ed448::public_key,
                                     rsa::public_key>
              && req::declares<K, family::verifier>
        explicit key(const K& k)
        : _key(k), _alg(_alg_of(k)) {
        }

        // An RSA key with its algorithm, RS256 or PS256; another algorithm is
        // std::invalid_argument
        SGCL_API explicit key(const rsa::public_key& k, algorithm alg);

        // The algorithm the key signs with
        SGCL_INLINE_HOT algorithm alg() const noexcept {
            return _alg;
        }

        // The COSE_Key's CBOR, deterministic (RFC 8949 §4.2.1): kty, alg and
        // the key's parameters
        vector<byte> to_bytes() const {
            return to_cbor().to_bytes(encoding::cbor::deterministic);
        }

        SGCL_API encoding::cbor to_cbor() const;

        // Whether signature is the key's over data, in COSE's form
        [[nodiscard]] SGCL_API bool verify(span<const byte> data, span<const byte> signature) const;

        // An ECDSA signature in DER (what WebAuthn's authenticators give),
        // verified: the key's algorithm being one of the three ESxxx
        [[nodiscard]] SGCL_API bool verify_der(span<const byte> data, span<const byte> signature) const;

        // The key as the module's type, when it is that one
        SGCL_INLINE_HOT const p256::public_key* p256() const noexcept {
            return std::get_if<p256::public_key>(&_key);
        }

        SGCL_INLINE_HOT const rsa::public_key* rsa() const noexcept {
            return std::get_if<rsa::public_key>(&_key);
        }

        SGCL_INLINE_HOT const ed25519::public_key* ed25519() const noexcept {
            return std::get_if<ed25519::public_key>(&_key);
        }

        SGCL_INLINE_HOT const ed448::public_key* ed448() const noexcept {
            return std::get_if<ed448::public_key>(&_key);
        }

        friend bool operator==(const key& a, const key& b) {
            return a._alg == b._alg && a.to_bytes() == b.to_bytes();
        }

    private:
        friend struct detail::KeyAccess;

        std::variant<p256::public_key, p384::public_key, p521::public_key, ed25519::public_key, rsa::public_key, ed448::public_key> _key;
        algorithm _alg;

        // The algorithm of each kind the template takes
        SGCL_INLINE_HOT static constexpr algorithm _alg_of(const p256::public_key&) noexcept {
            return algorithm::es256;
        }

        SGCL_INLINE_HOT static constexpr algorithm _alg_of(const p384::public_key&) noexcept {
            return algorithm::es384;
        }

        SGCL_INLINE_HOT static constexpr algorithm _alg_of(const p521::public_key&) noexcept {
            return algorithm::es512;
        }

        SGCL_INLINE_HOT static constexpr algorithm _alg_of(const ed25519::public_key&) noexcept {
            return algorithm::eddsa;
        }

        SGCL_INLINE_HOT static constexpr algorithm _alg_of(const ed448::public_key&) noexcept {
            return algorithm::eddsa;
        }

        SGCL_INLINE_HOT static constexpr algorithm _alg_of(const rsa::public_key&) noexcept {
            return algorithm::rs256;
        }

        template<class Bytes>
        void _ec(vector<encoding::cbor::member>& m, int crv, const Bytes& point, size_t n) const {
            using encoding::cbor;
            const auto* p = reinterpret_cast<const unsigned char*>(point.data());
            m.push_back({cbor(1), cbor(2)});
            m.push_back({cbor(3), cbor(detail::number(_alg))});
            m.push_back({cbor(-1), cbor(crv)});
            m.push_back({cbor(-2), detail::bstr(p + 1, n)});
            m.push_back({cbor(-3), detail::bstr(p + 1 + n, n)});
        }
    };

    namespace detail {
        // sign1 of each kind of key
        SGCL_API vector<byte> sign1_with(span<const byte> payload, const p256::private_key& k, span<const byte> external_aad);
        SGCL_API vector<byte> sign1_with(span<const byte> payload, const p384::private_key& k, span<const byte> external_aad);
        SGCL_API vector<byte> sign1_with(span<const byte> payload, const p521::private_key& k, span<const byte> external_aad);
        SGCL_API vector<byte> sign1_with(span<const byte> payload, const ed25519::private_key& k, span<const byte> external_aad);
        SGCL_API vector<byte> sign1_with(span<const byte> payload, const ed448::private_key& k, span<const byte> external_aad);
    }

    // COSE_Sign1 of payload, tagged 18, its protected header {1: alg}, no
    // unprotected parameters, the payload in the message. The key is of a
    // kind whose algorithm it names: ECDSA on P-256 (ES256), P-384 (ES384)
    // or P-521 (ES512), Ed25519 and Ed448 (EdDSA); an RSA key names its
    // algorithm (below); a key of another kind does not compile
    vector<byte> sign1(span<const byte> payload, const req::declares<family::signer> auto& k, span<const byte> external_aad = {})
    requires sgcl::detail::OneOf<decltype(k), p256::private_key, p384::private_key, p521::private_key, ed25519::private_key, ed448::private_key> {
        return detail::sign1_with(payload, k, external_aad);
    }

    // RS256 or PS256 (another algorithm: std::invalid_argument)
    SGCL_API vector<byte> sign1(span<const byte> payload, const rsa::private_key& k, algorithm alg, span<const byte> external_aad = {});

    // The payload of a COSE_Sign1 (tagged 18 or not) whose signature is
    // k's, its protected alg k's algorithm. errc::malformed for what is no
    // COSE_Sign1 (or one whose payload is detached), errc::unsupported for
    // a crit (label 2, RFC 9052 §3.1: header parameters the recipient must
    // understand, and none beyond alg is processed here; errc::malformed in
    // the unprotected header, where it must not stand), errc::verification
    // for another algorithm or a signature that does not verify
    [[nodiscard]] SGCL_API expected<vector<byte>, error> verify_sign1(span<const byte> message, const key& k,
                                                                  span<const byte> external_aad = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::cose::key) == 208);
    static_assert(alignof(sgcl::crypto::cose::key) == 8);
}
#endif
// ABI layout end
