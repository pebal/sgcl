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
#include <sgcl/crypto/detail/key_pem.h>   // IWYU pragma: keep (the bodies of mixin::private_key's PEM forms, which name detail::KeyPemForms through the key's type: a key with PKCS #8 includes it (mixin/private_key.h))
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/private_key.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>

#include <cstddef>

// Ed448 (RFC 8032 §5.2): signatures of 114 bytes under keys of 57, on the
// Edwards curve of the "Goldilocks" prime p = 2^448 - 2^224 - 1, at about
// 224 bits of security (Ed25519's 128); deterministic, as Ed25519. The
// signature of OpenPGP's Ed448 keys (RFC 9580), of TLS 1.3's ed448 scheme
// and of X.509 certificates with id-Ed448 (RFC 8410). Pure Ed448 with an
// optional context of up to 255 bytes (sign, verify), and Ed448ph, which
// signs SHAKE256(message, 64) (sign_prehashed, verify_prehashed): a
// signature of one form never verifies as the other (dom4's flag).
//
// A private key is a seed of 57 random bytes; SHAKE256(seed, 114) gives the
// secret scalar s (the first 57 bytes, the two low bits cleared, the top
// bit of byte 55 set, byte 56 zero) and the prefix the nonces come from
// (the other 57); the public key is A = s·B, 57 bytes.
//
// Verification is RFC 8032 §5.2.7's: R and A must be canonical encodings of
// points on the curve (a y of p or more, the unused bits of the last byte
// set, x = 0 with the sign bit set: refused), S below L, and the equation
// is the cofactored one, [4][S]B = [4]R + [4][k]A, as the RFC writes it.
//
// How it works. The field in eight 56-bit limbs with 128-bit products,
// 2^448 folded back as 2^224 + 1; points in projective coordinates (X : Y :
// Z) with the RFC's complete addition formula (§5.2.4; a = 1, d = -39081
// not a square, so one formula adds any two points, a point to itself
// too). s·B and r·B: 112 signed base-16 digits of the scalar (reduced mod
// L), each choosing one of eight precomputed affine multiples of 16^(2k)·B
// (a table of 56 x 8 points, 57 KB of read-only data, and 8 odd multiples
// for the verification, made by tools/ed448_table.py) by a scan of all eight under masks: 112 additions
// and 4 doublings, constant time. The verification's [S]B - [k]A, of
// public values: one chain of 446 doublings, the width-5 NAF digits of S and
// k (about 75 non-zero each) adding odd multiples of B (a table) and of A
// (eight made per call), variable time (Straus's method). A product in the
// field is three products of four limbs (the prime's own Karatsuba, φ =
// 2^224, φ² ≡ φ + 1): 48 multiplications of 64 bits.
// Scalars mod L by folding 2^446 ≡ 2^446 - L (224 bits) four times, a
// fixed count. What is secret: the seed, s, the prefix, each signature's r
// and every value from them until S; the public key, the message and the
// signature are public.
//
// The private key is a secret held in the object's own memory: move-only,
// clone() for a second one, zeroed on destruction and in an object moved
// from. seed() is a secret<57>.
namespace sgcl::inline v1::crypto::ed448 {
    inline constexpr size_t public_key_size = 57;
    inline constexpr size_t seed_size = 57;
    inline constexpr size_t signature_size = 114;
    inline constexpr size_t max_context_size = 255;

    class private_key;

    // A public key: a point of the curve as its 57 bytes, checked when made.
    // A value, copied freely
    class public_key {
    public:
        using families = sgcl::families<family::public_key, family::verifier>;

        // The key of 57 bytes: a canonical encoding of a point on the curve
        // (RFC 8032 §5.2.3), anything else invalid_key
        SGCL_API static expected<public_key, error> from_bytes(span<const byte> bytes) noexcept;

        // The key from a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.113)
        SGCL_API static expected<public_key, error> from_pkix_der(span<const byte> der) noexcept;

        SGCL_INLINE_HOT const array<byte, 57>& bytes() const noexcept {
            return _bytes;
        }

        // The SubjectPublicKeyInfo, 69 bytes
        SGCL_API vector<byte> to_pkix_der() const noexcept;

        // Whether signature is this key's Ed448 signature of message under
        // context (empty by default). A signature of another length or a
        // context longer than 255 bytes is false
        [[nodiscard]] SGCL_API bool verify(span<const byte> message, span<const byte> signature,
                                           span<const byte> context = {}) const noexcept;

        // The same for Ed448ph: signature is of SHAKE256(message, 64)
        [[nodiscard]] SGCL_API bool verify_prehashed(span<const byte> message, span<const byte> signature,
                                                     span<const byte> context = {}) const noexcept;

        SGCL_API friend bool operator==(const public_key& a, const public_key& b) noexcept;

    private:
        friend class private_key;

        array<byte, 57> _bytes{};

        public_key() noexcept = default;
    };

    // A private key: the seed, the scalar and the prefix it gives, and the
    // public key, made once when the key is made. The PEM and the encrypted
    // forms are mixin::private_key's, over to_pkcs8_der and from_pkcs8_der
    class private_key
    : public mixin::private_key<private_key> {
    public:
        using families = sgcl::families<family::private_key, family::signer>;
        using mixin::private_key<private_key>::from_pkcs8_der;
        using mixin::private_key<private_key>::to_pkcs8_der;

        // A seed of 57 bytes from crypto::random
        SGCL_API static private_key generate() noexcept;

        // The key of a seed of 57 bytes (RFC 8032's private key); another
        // length is invalid_key
        SGCL_API static expected<private_key, error> from_seed(span<const byte> seed) noexcept;

        // The key from a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.113):
        // the seed; a version 1 key whose public key is not the seed's is
        // invalid_key
        SGCL_API static expected<private_key, error> from_pkcs8_der(span<const byte> der) noexcept;

        private_key(const private_key&) = delete;
        private_key& operator=(const private_key&) = delete;

        // The object moved from is zeroed and is no key of any use until
        // assigned again (std::logic_error)
        SGCL_API private_key(private_key&& other) noexcept;
        SGCL_API private_key& operator=(private_key&& other) noexcept;
        SGCL_API ~private_key();

        // A second key of the same seed
        SGCL_API private_key clone() const;

        SGCL_API ed448::public_key public_key() const;

        // The seed, as a secret: move-only and zeroed when it goes
        SGCL_API secret<57> seed() const;

        // The Ed448 signature of message under context (RFC 8032 §5.2.6):
        // r = SHAKE256(dom4(0, context) || prefix || M, 114) mod L, R = r·B,
        // k = SHAKE256(dom4(0, context) || R || A || M, 114) mod L, S = r +
        // k·s mod L; R || S. A context longer than 255 bytes is a broken
        // contract: std::invalid_argument
        SGCL_API array<byte, 114> sign(span<const byte> message, span<const byte> context = {}) const;

        // Ed448ph: the signature of SHAKE256(message, 64), dom4's flag 1
        SGCL_API array<byte, 114> sign_prehashed(span<const byte> message, span<const byte> context = {}) const;

        // The PKCS #8 PrivateKeyInfo, 73 bytes, version 0 as OpenSSL writes
        // it: a secret_bytes, never managed memory
        SGCL_API secret_bytes to_pkcs8_der() const;

        // The same key, compared in constant time
        SGCL_API friend bool operator==(const private_key& a, const private_key& b);

    private:
        array<byte, 57> _seed{};
        array<byte, 57> _scalar{};   // s, clamped
        array<byte, 57> _prefix{};
        ed448::public_key _public;

        private_key() noexcept = default;

        SGCL_API void _derive() noexcept;
        SGCL_API void _check() const;
        SGCL_API void _wipe() noexcept;
        SGCL_API array<byte, 114> _sign(span<const byte> message, span<const byte> context, bool prehashed) const;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::ed448::public_key) == 57);
    static_assert(alignof(sgcl::crypto::ed448::public_key) == 1);
    static_assert(sizeof(sgcl::crypto::ed448::private_key) == 228);
    static_assert(alignof(sgcl::crypto::ed448::private_key) == 1);
}
#endif
// ABI layout end
