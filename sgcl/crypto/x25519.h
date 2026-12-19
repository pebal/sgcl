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

// X25519 (RFC 7748), Go's crypto/ecdh.X25519(): Diffie–Hellman on
// Curve25519. Two parties each make a private key, send the other the
// public key, and each computes the same 32-byte shared secret from its
// own private key and the other's public key — the key exchange of TLS 1.3,
// SSH, WireGuard, Signal. The shared secret is input to a key derivation
// (hkdf), not a key itself.
//
// A private key is 32 random bytes; the scalar is those bytes "clamped"
// (RFC 7748 §5) each time it is used. A public key is any 32 bytes, the u
// coordinate of a point: every string is accepted, as the RFC and Go have
// it, bit 255 ignored and a value of p or more reduced; a public key of
// small order gives the all-zero shared secret, which shared_secret
// refuses (errc::invalid_key, RFC 7748 §6.1).
//
// What is secret: the private key's bytes, the clamped scalar, every
// value of the ladder and the shared secret. The ladder takes the same
// steps whatever the bits (a conditional swap by masks, never a branch),
// the field arithmetic is constant time (detail/field25519.h), and the
// public key is computed by the constant-time fixed-base multiplication of
// Ed25519 (detail/edwards25519.h) mapped to the Montgomery curve. The peer's
// public key and the check that the result is not zero are not secret.
//
// The private key is a secret held in the object's own memory: move-only,
// clone() for a second one, zeroed on destruction and in an object moved
// from (detail::secure_zero). The shared secret and bytes() are secret<32>,
// which zero themselves in turn.
namespace sgcl::inline v1::crypto::x25519 {
    inline constexpr size_t public_key_size = 32;
    inline constexpr size_t private_key_size = 32;
    inline constexpr size_t shared_secret_size = 32;

    namespace detail {
        using namespace sgcl::crypto::detail;

        SGCL_INLINE_HOT void clamp(unsigned char* k) noexcept {
            k[0] &= 248;
            k[31] &= 127;
            k[31] |= 64;
        }

        // RFC 7748 §5: the Montgomery ladder over the 255 bits of the
        // clamped scalar k, x-only, with a conditional swap by masks each
        // step. out = the u coordinate of k·u, canonical
        SGCL_API void scalarmult(unsigned char* out, const unsigned char* scalar, const unsigned char* point) noexcept;

        // k·9, the public key of a private key: the fixed-base
        // multiplication of Ed25519, whose base point is the one of u = 9,
        // mapped by u = (1 + y)/(1 - y) = (Z + Y)/(Z - Y). Constant time,
        // and five times faster than the ladder
        SGCL_API void scalarmult_base(unsigned char* out, const unsigned char* scalar) noexcept;
    }

    // A peer's public key: the u coordinate of a point, 32 bytes. Any 32
    // bytes are one (RFC 7748 §5); a value, copied freely
    class public_key {
    public:
        using families = sgcl::families<family::public_key>;

        // The key of 32 bytes; another length is invalid_key
        SGCL_INLINE_HOT static expected<public_key, error> from_bytes(span<const byte> bytes) noexcept {
            if (bytes.size() != public_key_size) {
                return unexpected<error>(error(errc::invalid_key, string("an X25519 public key is 32 bytes")));
            }
            public_key k;
            std::memcpy(k._bytes.data(), bytes.data(), public_key_size);
            return k;
        }

        // The key from a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.110)
        SGCL_INLINE_HOT static expected<public_key, error> from_pkix_der(span<const byte> der) noexcept {
            public_key k;
            auto r = detail::der_read_pkix(der, detail::oid_x25519, detail::bytes(k._bytes.data()));
            if (!r) {
                return unexpected<error>(r.error());
            }
            return k;
        }

        SGCL_INLINE_HOT const array<byte, 32>& bytes() const noexcept {
            return _bytes;
        }

        // The SubjectPublicKeyInfo, 44 bytes
        SGCL_API vector<byte> to_pkix_der() const noexcept;

        SGCL_INLINE_HOT friend bool operator==(const public_key& a, const public_key& b) noexcept {
            return std::memcmp(a._bytes.data(), b._bytes.data(), public_key_size) == 0;
        }

    private:
        friend class private_key;

        array<byte, 32> _bytes{};

        public_key() noexcept = default;
    };

    // A private key: 32 secret bytes and the public key they give, which is
    // computed once when the key is made. The PEM and the encrypted forms
    // are mixin::private_key's, over to_pkcs8_der and from_pkcs8_der
    class private_key
    : public mixin::private_key<private_key> {
    public:
        using families = sgcl::families<family::key_agreement, family::private_key>;
        using mixin::private_key<private_key>::from_pkcs8_der;
        using mixin::private_key<private_key>::to_pkcs8_der;

        // 32 bytes from crypto::random
        SGCL_INLINE_HOT static private_key generate() noexcept {
            private_key k;
            random::fill(span<byte>(k._secret.data(), k._secret.size()));
            k._derive();
            return k;
        }

        // The key of 32 bytes (any 32 bytes are one; they are clamped when
        // used); another length is invalid_key
        SGCL_INLINE_HOT static expected<private_key, error> from_bytes(span<const byte> bytes) noexcept {
            if (bytes.size() != private_key_size) {
                return unexpected<error>(error(errc::invalid_key, string("an X25519 private key is 32 bytes")));
            }
            private_key k;
            std::memcpy(k._secret.data(), bytes.data(), private_key_size);
            k._derive();
            return k;
        }

        // The key from a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.110);
        // a version 1 key whose public key is not the one its private key
        // gives is invalid_key
        SGCL_API static expected<private_key, error> from_pkcs8_der(span<const byte> der) noexcept;

        private_key(const private_key&) = delete;
        private_key& operator=(const private_key&) = delete;

        // The object moved from is zeroed and is no key of any use until
        // assigned again
        SGCL_INLINE_HOT private_key(private_key&& other) noexcept
        : _secret(other._secret), _public(other._public) {
            other._wipe();
        }

        SGCL_INLINE_HOT private_key& operator=(private_key&& other) noexcept {
            if (this != &other) {
                _secret = other._secret;
                _public = other._public;
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~private_key() {
            _wipe();
        }

        // A second key of the same bytes
        SGCL_INLINE_HOT private_key clone() const {
            _check();
            private_key k;
            k._secret = _secret;
            k._public = _public;
            return k;
        }

        SGCL_INLINE_HOT x25519::public_key public_key() const {
            _check();
            return _public;
        }

        // The 32 secret bytes, as given or generated (not clamped), as a
        // secret: move-only and zeroed when it goes
        SGCL_INLINE_HOT secret<32> bytes() const {
            _check();
            auto s = detail::SecretAccess::make<32>();
            std::memcpy(detail::SecretAccess::data(s), _secret.data(), 32);
            return s;
        }

        // The secret shared with the owner of peer: X25519(private, peer).
        // The all-zero result of a peer's key of small order is
        // errc::invalid_key (RFC 7748 §6.1), found with no branch on the
        // secret bytes
        SGCL_API expected<secret<32>, error> shared_secret(const x25519::public_key& peer) const;

        // The PKCS #8 PrivateKeyInfo, 48 bytes, version 0 as Go and OpenSSL
        // write it. It holds the secret: a secret_bytes (48 bytes in the
        // object itself), never managed memory
        SGCL_INLINE_HOT secret_bytes to_pkcs8_der() const {
            _check();
            return detail::der_pkcs8(detail::oid_x25519, detail::bytes(_secret.data()));
        }


        // The same key, compared in constant time; a key moved from is
        // std::logic_error, as everywhere
        SGCL_INLINE_HOT friend bool operator==(const private_key& a, const private_key& b) {
            a._check();
            b._check();
            return constant_time::equal(a._secret, b._secret);
        }

    private:
        array<byte, 32> _secret{};
        x25519::public_key _public;

        private_key() noexcept = default;

        SGCL_INLINE_HOT void _derive() noexcept {
            detail::scalarmult_base(detail::bytes(_public._bytes.data()), detail::bytes(_secret.data()));
        }

        // A key moved from: its public key, which no private key has, is
        // all zeros (wiped); every operation on it is std::logic_error, as
        // on every key of the module
        SGCL_API void _check() const;

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero_object(_secret);
            detail::secure_zero_object(_public._bytes);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::x25519::public_key) == 32);
    static_assert(alignof(sgcl::crypto::x25519::public_key) == 1);
    static_assert(sizeof(sgcl::crypto::x25519::private_key) == 64);
    static_assert(alignof(sgcl::crypto::x25519::private_key) == 1);
}
#endif
// ABI layout end
