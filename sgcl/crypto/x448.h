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

// X448 (RFC 7748): Diffie–Hellman on Curve448, as x25519 on Curve25519, at
// about 224 bits of security: two parties exchange public keys and each
// computes the same 56-byte shared secret, input to a key derivation (hkdf)
// — OpenPGP's X448 keys (RFC 9580), HPKE's DHKEM(X448, HKDF-SHA512), TLS
// 1.3's x448 group.
//
// A private key is 56 random bytes, "clamped" when used (RFC 7748 §5: the
// two low bits cleared, the top bit set). A public key is any 56 bytes, the
// u coordinate of a point (a value of p or more taken reduced, as the RFC
// has it); a peer's key of small order gives the all-zero shared secret,
// which shared_secret refuses (errc::invalid_key, §6.2).
//
// How it works. shared_secret: the Montgomery ladder of §5 over the 448
// bits of the clamped scalar, x-only, a conditional swap by masks each
// step (a24 = 39081), in the field of ed448.h (eight 56-bit limbs), then one
// inversion. The public key: the fixed-base multiplication of Ed448 (its
// table, 112 additions) and the map u = y^2/x^2 from Ed448's curve, which
// takes Ed448's base point to u = 5 (checked by the tests against the
// ladder): about a quarter of the ladder's time. Constant time throughout
// for the private key; the check of the zero result is not secret.
//
// The private key is a secret held in the object's own memory: move-only,
// clone() for a second one, zeroed on destruction and in an object moved
// from. The shared secret and bytes() are secret<56>.
namespace sgcl::inline v1::crypto::x448 {
    inline constexpr size_t public_key_size = 56;
    inline constexpr size_t private_key_size = 56;
    inline constexpr size_t shared_secret_size = 56;

    class private_key;

    // A peer's public key: the u coordinate of a point, 56 bytes. Any 56
    // bytes are one (RFC 7748 §5); a value, copied freely
    class public_key {
    public:
        using families = sgcl::families<family::public_key>;

        // The key of 56 bytes; another length is invalid_key
        SGCL_API static expected<public_key, error> from_bytes(span<const byte> bytes) noexcept;

        // The key from a SubjectPublicKeyInfo (RFC 8410, OID 1.3.101.111)
        SGCL_API static expected<public_key, error> from_pkix_der(span<const byte> der) noexcept;

        SGCL_INLINE_HOT const array<byte, 56>& bytes() const noexcept {
            return _bytes;
        }

        // The SubjectPublicKeyInfo, 68 bytes
        SGCL_API vector<byte> to_pkix_der() const noexcept;

        SGCL_API friend bool operator==(const public_key& a, const public_key& b) noexcept;

    private:
        friend class private_key;

        array<byte, 56> _bytes{};

        public_key() noexcept = default;
    };

    // A private key: 56 secret bytes and the public key they give, computed
    // once when the key is made. The PEM and the encrypted forms are
    // mixin::private_key's, over to_pkcs8_der and from_pkcs8_der
    class private_key
    : public mixin::private_key<private_key> {
    public:
        using families = sgcl::families<family::key_agreement, family::private_key>;
        using mixin::private_key<private_key>::from_pkcs8_der;
        using mixin::private_key<private_key>::to_pkcs8_der;

        // 56 bytes from crypto::random
        SGCL_API static private_key generate() noexcept;

        // The key of 56 bytes (any 56 bytes are one); another length is
        // invalid_key
        SGCL_API static expected<private_key, error> from_bytes(span<const byte> bytes) noexcept;

        // The key from a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.111);
        // a version 1 key whose public key is not its own is invalid_key
        SGCL_API static expected<private_key, error> from_pkcs8_der(span<const byte> der) noexcept;

        private_key(const private_key&) = delete;
        private_key& operator=(const private_key&) = delete;

        // The object moved from is zeroed and is no key of any use until
        // assigned again (std::logic_error)
        SGCL_API private_key(private_key&& other) noexcept;
        SGCL_API private_key& operator=(private_key&& other) noexcept;
        SGCL_API ~private_key();

        SGCL_API private_key clone() const;

        SGCL_API x448::public_key public_key() const;

        // The 56 secret bytes, as given or generated (not clamped)
        SGCL_API secret<56> bytes() const;

        // X448(private, peer); the all-zero result of a peer's key of small
        // order is errc::invalid_key (RFC 7748 §6.2)
        SGCL_API expected<secret<56>, error> shared_secret(const x448::public_key& peer) const;

        // The PKCS #8 PrivateKeyInfo, 72 bytes, version 0: a secret_bytes
        SGCL_API secret_bytes to_pkcs8_der() const;

        // The same key, compared in constant time
        SGCL_API friend bool operator==(const private_key& a, const private_key& b);

    private:
        array<byte, 56> _secret{};
        x448::public_key _public;

        private_key() noexcept = default;

        SGCL_API void _derive() noexcept;
        SGCL_API void _check() const;
        SGCL_API void _wipe() noexcept;
    };

    namespace detail {
        // X448(k, u) of RFC 7748 §5 on 56 bytes each, the function the RFC's
        // vectors are written for: the scalar clamped, the all-zero result
        // given as it is (no check)
        SGCL_API void scalarmult(unsigned char* out, const unsigned char* scalar, const unsigned char* point) noexcept;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::x448::public_key) == 56);
    static_assert(alignof(sgcl::crypto::x448::public_key) == 1);
    static_assert(sizeof(sgcl::crypto::x448::private_key) == 112);
    static_assert(alignof(sgcl::crypto::x448::private_key) == 1);
}
#endif
// ABI layout end
