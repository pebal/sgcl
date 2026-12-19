//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/der25519.h>
#include <sgcl/crypto/detail/edwards25519.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/key_pem.h>   // IWYU pragma: keep (the bodies of mixin::private_key's PEM forms, which name detail::KeyPemForms through the key's type: a key with PKCS #8 includes it (mixin/private_key.h))
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/private_key.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstring>

// Ed25519 (RFC 8032 §5.1), Go's crypto/ed25519: signatures of 64 bytes
// under keys of 32, deterministic (the same key and message give the same
// signature, no random number at signing), the signature of SSH keys, of
// TLS 1.3 certificates, of package managers and of JWTs (EdDSA). Pure
// Ed25519 only: the message is signed as it is, not a digest of it
// (Ed25519ph and Ed25519ctx are not here, as they are not in Go's default).
//
// A private key is a seed of 32 random bytes. SHA-512 of the seed gives
// the secret scalar s (the first half, "clamped") and the prefix (the
// second half) the nonces are derived from; the public key is the point
// A = s·B, 32 bytes.
//
// Verification is Go's and RFC 8032's: S must be below L, the public key
// A must be a canonical encoding of a point on the curve (a y of p or more
// is refused, and so is x = 0 with the sign bit set: the strict decoding
// of RFC 8032 §5.1.3, where Go takes such an A reduced), R is compared as
// bytes with the encoding of S·B - k·A, so a non-canonical R never
// matches, and the equation is the one without the cofactor, [S]B = R +
// [k]A. Points of small order are not refused, as neither the RFC nor Go
// refuses them.
//
// What is secret: the seed, the scalar s, the prefix, the nonce r of each
// signature and every value computed from them until S = r + k·s mod L;
// the multiplication r·B and the scalar arithmetic are constant time
// (detail/edwards25519.h). The public key, the message, the signature and
// everything the verification computes are public, and the verification
// takes branches on them.
//
// The private key is a secret held in the object's own memory: move-only,
// clone() for a second one, zeroed on destruction and in an object moved
// from. seed() and bytes() are secret<32> and secret<64>, which zero
// themselves in turn.
namespace sgcl::inline v1::crypto::ed25519 {
    inline constexpr size_t public_key_size = 32;
    inline constexpr size_t private_key_size = 64;   // the seed and the public key, as Go's PrivateKey
    inline constexpr size_t seed_size = 32;
    inline constexpr size_t signature_size = 64;

    namespace detail {
        using namespace sgcl::crypto::detail;
    }

    class private_key;

    // A public key: a point of the curve, kept both as its 32 bytes and
    // decompressed (negated, as the verification uses it). A value, copied
    // freely
    class public_key {
    public:
        using families = sgcl::families<family::public_key, family::verifier>;

        // The key of 32 bytes: a canonical encoding of a point on the curve
        // (RFC 8032 §5.1.3), anything else invalid_key
        SGCL_API static expected<public_key, error> from_bytes(span<const byte> bytes) noexcept;

        // The key from a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.112)
        SGCL_INLINE_HOT static expected<public_key, error> from_pkix_der(span<const byte> der) noexcept {
            unsigned char key[32];
            auto r = detail::der_read_pkix(der, detail::oid_ed25519, key);
            if (!r) {
                return unexpected<error>(r.error());
            }
            return from_bytes(span<const byte>(reinterpret_cast<const byte*>(key), 32));
        }

        SGCL_INLINE_HOT const array<byte, 32>& bytes() const noexcept {
            return _bytes;
        }

        // The SubjectPublicKeyInfo, 44 bytes
        SGCL_API vector<byte> to_pkix_der() const noexcept;

        // Whether signature is this key's signature of message (bytes or
        // text). A signature of another length is false. [[nodiscard]]: a
        // check whose result is dropped was never made
        [[nodiscard]] SGCL_INLINE_HOT bool verify(span<const byte> message, span<const byte> signature) const noexcept {
            return _verify(message, signature);
        }

        SGCL_INLINE_HOT friend bool operator==(const public_key& a, const public_key& b) noexcept {
            return std::memcmp(a._bytes.data(), b._bytes.data(), public_key_size) == 0;
        }

    private:
        friend class private_key;

        array<byte, 32> _bytes{};
        detail::GeP3 _minus_a{};   // -A

        public_key() noexcept = default;

        SGCL_API bool _verify(span<const byte> message, span<const byte> signature) const noexcept;
    };

    // A private key: the seed, the scalar and the prefix it gives, and the
    // public key, all made once when the key is made. The PEM and the
    // encrypted forms are mixin::private_key's, over to_pkcs8_der and
    // from_pkcs8_der
    class private_key
    : public mixin::private_key<private_key> {
    public:
        using families = sgcl::families<family::private_key, family::signer>;
        using mixin::private_key<private_key>::from_pkcs8_der;
        using mixin::private_key<private_key>::to_pkcs8_der;

        // A seed of 32 bytes from crypto::random
        SGCL_INLINE_HOT static private_key generate() noexcept {
            unsigned char seed[32];
            random::fill(span<byte>(reinterpret_cast<byte*>(seed), 32));
            private_key k(seed);
            detail::secure_zero(seed, sizeof seed);
            return k;
        }

        // The key of a seed of 32 bytes (RFC 8032's private key); another
        // length is invalid_key
        SGCL_INLINE_HOT static expected<private_key, error> from_seed(span<const byte> seed) noexcept {
            if (seed.size() != seed_size) {
                return unexpected<error>(error(errc::invalid_key, string("an Ed25519 seed is 32 bytes")));
            }
            return private_key(detail::bytes(seed.data()));
        }

        // The key of 64 bytes, the seed and the public key, as Go's
        // PrivateKey and bytes() hold them; a public half that is not the
        // one the seed gives is invalid_key (signing under a mismatched
        // pair would give away the key)
        SGCL_INLINE_HOT static expected<private_key, error> from_private_bytes(span<const byte> bytes) noexcept {
            if (bytes.size() != private_key_size) {
                return unexpected<error>(error(errc::invalid_key, string("an Ed25519 private key is 64 bytes")));
            }
            private_key k(detail::bytes(bytes.data()));
            if (std::memcmp(k._public._bytes.data(), bytes.data() + 32, 32) != 0) {
                return unexpected<error>(error(errc::invalid_key, string("the public half is not the seed's")));
            }
            return k;
        }

        // The key from a PKCS #8 PrivateKeyInfo (RFC 8410, OID
        // 1.3.101.112): the seed; a version 1 key whose public key is not
        // the seed's is invalid_key
        SGCL_API static expected<private_key, error> from_pkcs8_der(span<const byte> der) noexcept;

        private_key(const private_key&) = delete;
        private_key& operator=(const private_key&) = delete;

        // The object moved from is zeroed and is no key of any use until
        // assigned again
        SGCL_INLINE_HOT private_key(private_key&& other) noexcept
        : _seed(other._seed), _scalar(other._scalar), _prefix(other._prefix), _public(other._public) {
            other._wipe();
        }

        SGCL_API private_key& operator=(private_key&& other) noexcept;

        SGCL_INLINE_HOT ~private_key() {
            _wipe();
        }

        // A second key of the same seed
        SGCL_API private_key clone() const;

        SGCL_INLINE_HOT ed25519::public_key public_key() const {
            _check();
            return _public;
        }

        // The seed, as a secret: move-only and zeroed when it goes
        SGCL_INLINE_HOT secret<32> seed() const {
            _check();
            auto s = detail::SecretAccess::make<32>();
            std::memcpy(detail::SecretAccess::data(s), _seed.data(), 32);
            return s;
        }

        // The seed and the public key, 64 bytes (Go's PrivateKey), which
        // from_private_bytes takes back, as a secret
        SGCL_INLINE_HOT secret<64> bytes() const {
            _check();
            auto s = detail::SecretAccess::make<64>();
            std::memcpy(detail::SecretAccess::data(s), _seed.data(), 32);
            std::memcpy(detail::SecretAccess::data(s) + 32, _public._bytes.data(), 32);
            return s;
        }

        // The signature of message (bytes or text), RFC 8032 §5.1.6:
        // r = SHA-512(prefix || M) mod L, R = r·B, k = SHA-512(R || A || M)
        // mod L, S = r + k·s mod L; R || S
        SGCL_INLINE_HOT array<byte, 64> sign(span<const byte> message) const {
            _check();
            array<byte, 64> out;
            _sign(detail::bytes(out.data()), message);
            return out;
        }

        // The PKCS #8 PrivateKeyInfo, 48 bytes, version 0 as Go and OpenSSL
        // write it. It holds the seed: a secret_bytes (48 bytes in the object
        // itself), never managed memory
        SGCL_INLINE_HOT secret_bytes to_pkcs8_der() const {
            _check();
            return detail::der_pkcs8(detail::oid_ed25519, detail::bytes(_seed.data()));
        }

        // The same key, compared in constant time; a key moved from is
        // std::logic_error, as everywhere
        SGCL_INLINE_HOT friend bool operator==(const private_key& a, const private_key& b) {
            a._check();
            b._check();
            return constant_time::equal(a._seed, b._seed);
        }

    private:
        array<byte, 32> _seed{};
        array<byte, 32> _scalar{};   // s, clamped
        array<byte, 32> _prefix{};
        ed25519::public_key _public;

        private_key() noexcept = default;

        // The key of a seed of 32 bytes (RFC 8032 §5.1.5)
        SGCL_API explicit private_key(const unsigned char* seed) noexcept;

        SGCL_API void _sign(unsigned char* out, span<const byte> message) const noexcept;

        // A key moved from: its public key, which no private key has, is
        // all zeros (wiped); every operation on it is std::logic_error, as
        // on every key of the module
        SGCL_API void _check() const;

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_seed);
            detail::secure_zero_object(_scalar);
            detail::secure_zero_object(_prefix);
            detail::secure_zero_object(_public);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::ed25519::public_key) == 192);
    static_assert(alignof(sgcl::crypto::ed25519::public_key) == 8);
    static_assert(sizeof(sgcl::crypto::ed25519::private_key) == 288);
    static_assert(alignof(sgcl::crypto::ed25519::private_key) == 8);
}
#endif
// ABI layout end
