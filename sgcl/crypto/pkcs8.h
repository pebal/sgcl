//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/scrypt.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>

#include <cstdint>

// Private keys sealed under a password (PKCS #8 EncryptedPrivateKeyInfo, RFC
// 5958 §3): what `openssl genpkey -aes256`, `openssl pkcs8 -topk8`, Java's
// keytool, .NET and Python's cryptography write. Written: PBES2 (RFC 8018
// §6.2) with PBKDF2-HMAC-SHA-256 or scrypt (RFC 7914 §7) and AES-256-CBC.
// Read: PBES2 with PBKDF2 (HMAC-SHA-1 to SHA-512) or scrypt and AES-128/192/
// 256-CBC, DES-EDE3-CBC, DES-CBC or RC2-CBC; PBES1 (MD5 or SHA-1 with DES or
// RC2); the PBEs of PKCS #12 (two- and three-key 3DES, RC2-128, RC2-40). RC4
// is refused, named. The key types read and write these through their
// from_pem / to_pem and from_pkcs8_der / to_pkcs8_der taking a password.
//
// Secrets: the decrypted key goes from the cipher into plain memory (a
// secret_bytes), never into managed memory; the CBC padding is checked in
// constant time; DES and RC2 look their tables up in constant time.
namespace sgcl::inline v1::crypto::pkcs8 {
    // The key derivation a key is sealed with (PBES2, RFC 8018 §6.2)
    enum class kdf : uint8_t {
        pbkdf2,   // PBKDF2 with HMAC-SHA-256 (RFC 8018 §5.2): what every reader takes
        scrypt    // scrypt (RFC 7914 §7): memory-hard; OpenSSL and Python read it, Java and .NET do not
    };

    // How a key is sealed (write) and how much a sealed key may ask of the
    // reader (read): the writer's fields first, then the reader's limits
    struct options {
        pkcs8::kdf kdf = pkcs8::kdf::pbkdf2;     // write
        uint32_t iterations = 600000;            // write: PBKDF2's count (OWASP 2023 for HMAC-SHA-256)
        crypto::scrypt::options scrypt;          // write: N 32768, r 8, p 1 (32 MiB)
        uint32_t max_iterations = 1000000;       // read: a PBKDF2, PBKDF1 or PKCS #12 count above it is errc::unsupported (pkcs12's)
        uint64_t max_memory = 268435456;         // read: scrypt's 128 r N p bytes above it (256 MiB) is errc::unsupported
    };

    // The EncryptedPrivateKeyInfo (DER) of a PrivateKeyInfo: PBES2 with
    // o.kdf and AES-256-CBC, a random 16-byte salt and IV.
    // std::invalid_argument for iterations of 0 or scrypt costs out of range
    SGCL_API vector<byte> encrypt(span<const byte> private_key_info, span<const byte> password, const options& o = {});

    // The PrivateKeyInfo of an EncryptedPrivateKeyInfo (DER), in plain
    // memory, as DER: one decrypted in BER (an indefinite length, a string in
    // pieces, a long length, as OpenSSL reads it) is written in its definite
    // form; bytes that are one SEQUENCE by a DER header (a definite length in
    // its shortest form over the rest) but read as neither DER nor BER are
    // returned as they decrypted. Only one SEQUENCE is
    // checked, not a PrivateKeyInfo: the key's reader judges the rest.
    // errc::authentication "the key does not decrypt (a wrong password?)"
    // for a wrong password: a padding that does not read, and the same for
    // a padding that reads before bytes that are not one SEQUENCE (about one
    // wrong password in 256 passes the padding by chance; no MAC tells it
    // from damage, and two answers would be a padding oracle). Not closed:
    // a padding that reads before one SEQUENCE is a success; a key
    // derivation per query bounds that. Nor the time: a padding that does
    // not read returns before the SEQUENCE's check, one that reads runs it;
    // accepted while a query costs the derivation and the work after the
    // padding stays small beside it, it stops holding where an outsider
    // submits altered files and times many answers, or for a low count;
    // evening it out would cost every success constant work, so such a
    // program limits its attempts or pads the time. errc::unsupported for
    // RC4 and anything not listed above (named) and for a count past
    // o.max_iterations or memory past o.max_memory, errc::malformed for DER
    // that does not read
    SGCL_API expected<secret_bytes, error> decrypt(span<const byte> encrypted_private_key_info, span<const byte> password,
                                                   const options& o = {}) noexcept;
}

namespace sgcl::inline v1::crypto::detail {
    SGCL_API expected<secret_bytes, error> pkcs8_decrypt(const slice<const byte>& encrypted_private_key_info, span<const byte> password,
                                                         const pkcs8::options& o) noexcept;
}

namespace sgcl::inline v1::crypto::pkcs8 {
    // The same (its answers and its limit of the time) of bytes that have
    // an owner (a vector, a slice), read where they lie; the span form
    // copies them once first (the parse's elements are views of the bytes)
    inline expected<secret_bytes, error> decrypt(const req::declares<sgcl::family::bytes> auto& encrypted_private_key_info,
                                                span<const byte> password, const options& o = {}) noexcept {
        return crypto::detail::pkcs8_decrypt(slice<const byte>(encrypted_private_key_info), password, o);
    }

    // An expected of such an object, passed whole (decrypt(io::read_file(p),
    // pw)), is taken as its value: read as the object is; without a value,
    // bad_expected_access<E> with the error's message, as decrypt(*e, pw)
    // throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    expected<secret_bytes, error> decrypt(const expected<B, E>& encrypted_private_key_info, span<const byte> password, const options& o = {}) {
        return pkcs8::decrypt(encrypted_private_key_info.value(), password, o);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::pkcs8::options) == 32);
    static_assert(alignof(sgcl::crypto::pkcs8::options) == 8);
}
#endif
// ABI layout end
