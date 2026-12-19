//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// The DER forms of the keys of X25519, Ed25519, X448 and Ed448 (RFC 8410):
// a public key in a SubjectPublicKeyInfo (RFC 5280 §4.1.2.7), a private key
// in a PKCS #8 PrivateKeyInfo / OneAsymmetricKey (RFC 5208, RFC 5958), each
// key 32 bytes (56 for X448, 57 for Ed448) and the algorithm an OID with no
// parameters:
//
//   SubjectPublicKeyInfo ::= SEQUENCE { SEQUENCE { OID }, BIT STRING (0 unused bits, key) }
//   OneAsymmetricKey     ::= SEQUENCE { INTEGER 0 or 1, SEQUENCE { OID },
//                                       OCTET STRING { OCTET STRING key },
//                                       [0] attributes OPTIONAL, [1] public key OPTIONAL (version 1 only) }
//
// Written as OpenSSL and Go write them: the private form at version 0 with
// neither of the optional fields. Read strictly as DER: definite, minimal
// lengths, nothing after the outer SEQUENCE, the OID one of the two, no
// parameters; attributes are skipped; a public key beside the private one
// must be the one the private key gives (the caller checks). Read with
// the module's one DER reader (der.h).
namespace sgcl::inline v1::crypto::detail {
    // the OID's body: 1.3.101.110 (X25519), 1.3.101.111 (X448), 1.3.101.112
    // (Ed25519) or 1.3.101.113 (Ed448)
    inline constexpr unsigned char oid_x25519 = 0x6e;
    inline constexpr unsigned char oid_x448 = 0x6f;
    inline constexpr unsigned char oid_ed25519 = 0x70;
    inline constexpr unsigned char oid_ed448 = 0x71;

    SGCL_INLINE_HOT vector<byte> der_bytes(const unsigned char* p, size_t n) noexcept {
        vector<byte> out(n);
        sgcl::detail::copy_bytes(out.data(), p, n);
        return out;
    }

    SGCL_INLINE_HOT vector<byte> der_pkix(unsigned char oid, const unsigned char* key) noexcept {
        unsigned char d[44] = {0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, oid, 0x03, 0x21, 0x00};
        std::memcpy(d + 12, key, 32);
        return der_bytes(d, sizeof d);
    }

    // the private key's 32 bytes are a secret: written straight into the
    // secret_bytes (48 bytes, in the object itself), never in managed memory
    SGCL_API secret_bytes der_pkcs8(unsigned char oid, const unsigned char* key) noexcept;

    inline error der_malformed(const DerReader& at, const char* what) noexcept {
        return error(errc::malformed, uint64_t(at.offset()), string(what));
    }

    // The SubjectPublicKeyInfo of a key of n bytes (n < 64)
    SGCL_API vector<byte> der_pkix_sized(unsigned char oid, const unsigned char* key, size_t n) noexcept;

    // The PrivateKeyInfo of a key of n bytes (n < 64), version 0
    SGCL_API secret_bytes der_pkcs8_sized(unsigned char oid, const unsigned char* key, size_t n) noexcept;

    // AlgorithmIdentifier: SEQUENCE { OID 1.3.101.x } with no parameters.
    // Another OID of the same shape (another of the four curves) is
    // unsupported; anything else is malformed or unsupported alike
    SGCL_API expected<void, error> der_algorithm(DerReader& r, unsigned char oid) noexcept;

    // The 32 bytes of the key in a SubjectPublicKeyInfo
    SGCL_API expected<void, error> der_read_pkix(span<const byte> der, unsigned char oid, unsigned char* key) noexcept;

    // The 32 bytes of the key in a PrivateKeyInfo; has_public says whether
    // a version 1 key carried its public key too, copied into public_key
    SGCL_API expected<void, error> der_read_pkcs8(span<const byte> der, unsigned char oid, unsigned char* key,
                                                bool& has_public, unsigned char* public_key) noexcept;

    // The same for keys of n bytes (n < 64): the public key's n and the
    // private key's (public_n, X448's and Ed448's are the private key's
    // length too)
    SGCL_API expected<void, error> der_read_pkix_sized(span<const byte> der, unsigned char oid, unsigned char* key, size_t n) noexcept;
    SGCL_API expected<void, error> der_read_pkcs8_sized(span<const byte> der, unsigned char oid, unsigned char* key, size_t n,
                                                        bool& has_public, unsigned char* public_key, size_t public_n) noexcept;
}
