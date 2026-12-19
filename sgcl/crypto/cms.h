//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>

// CMS, the Cryptographic Message Syntax (RFC 5652): data signed
// (SignedData) and data encrypted to the holders of certificates
// (EnvelopedData, and AuthEnvelopedData of RFC 5083), what S/MIME (RFC
// 8551), signed firmware and packages, PDF and code signatures carry.
//
// Signed: by the module's keys of every kind (RSA PKCS #1 v1.5 with
// SHA-256, ECDSA on P-256, P-384, P-521 with SHA-256, -384, -512, Ed25519
// with SHA-512 per RFC 8419), signed attributes always (content type,
// message digest, signing time); read also RSASSA-PSS, rsaEncryption as the
// signature algorithm (OpenSSL's), and signatures without signed
// attributes. Encrypted: AES-256-GCM (AuthEnvelopedData, S/MIME 4.0's) or
// AES-256-CBC (EnvelopedData, for older readers); the content key to an RSA
// certificate by RSAES-OAEP (SHA-256) and to a P-256, P-384 or P-521
// certificate by ephemeral-static ECDH (RFC 5753) with the X9.63 KDF and
// AES key wrap. Read also AES-128/192 and OAEP of SHA-1 to SHA-512.
// Refused, named in the error: RSA PKCS #1 v1.5 key transport (the
// Bleichenbacher oracle), 3DES, RC2, SHA-1 and MD5 signatures.
//
// Secrets: the content key is made and unwrapped in plain memory; an RSA
// key transport that does not decrypt goes on with a random content key
// (RFC 3218 2.3.2) so that it fails as a wrong tag fails; the GCM tag and
// the CBC padding are checked in constant time.
namespace sgcl::inline v1::crypto::cms {
    // How a signature is made
    struct sign_options {
        bool detached = false;                      // the content left out of the SignedData (S/MIME's multipart/signed)
        bool include_certificates = true;           // the signer's certificate, and `certificates`, in the SignedData
        x509::chain certificates;                   // more to include: the intermediates of the signer's chain
        optional<time::datetime> signing_time;      // the signingTime attribute; nullopt: now
    };

    // How a signature is verified: the signer's chain under x509's options
    // (roots, intermediates besides the SignedData's, the time, the key
    // usages: empty asks for emailProtection, as OpenSSL's cms -verify)
    struct verify_options {
        x509::verify_options chain;
        x509::chain certificates;                   // signers' certificates the SignedData does not carry
        size_t max_signers = 64;                    // SignerInfos verified at most (each hashes the content and
                                                    // builds a chain); more is errc::unsupported
    };

    // What a verification gives: the content, the first signer's verified
    // chain (the signer first), its signing time when it gave one
    struct verified {
        vector<byte> content;
        x509::chain signer;
        optional<time::datetime> signing_time;
    };

    // How data is encrypted
    enum class content_cipher : uint8_t {
        aes256_gcm,                                 // AuthEnvelopedData (RFC 5083): S/MIME 4.0's
        aes256_cbc                                  // EnvelopedData: for readers without AuthEnvelopedData
    };

    struct encrypt_options {
        content_cipher cipher = content_cipher::aes256_gcm;
    };
}

namespace sgcl::inline v1::crypto::cms {
    // A SignedData (ContentInfo, DER) of the content by the signer's key: the
    // certificate's key, of any kind the module signs with (x509::signing_key
    // of the typed keys, pkcs12::signing_key). A key that does not sign is
    // the error: a token's failure with the token's code and message,
    // errc::closed for a closed pkcs12 file's key (DESIGN 1035).
    // std::invalid_argument for a certificate of another key or an Ed448 key
    SGCL_API expected<vector<byte>, error> sign(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key,
                                                const sign_options& o);

    SGCL_API expected<vector<byte>, error> sign(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key);

    namespace detail {
        SGCL_API expected<verified, error> verify(const slice<const byte>& der, const span<const byte>* detached, const verify_options& o);

        // The public forms' body: every failure as the module's error
        SGCL_API expected<verified, error> verify_caught(const slice<const byte>& der, const span<const byte>* detached, const verify_options& o) noexcept;
    }

    // The content of a SignedData (DER or BER) whose every signature
    // verifies under its signer's certificate (carried, or among
    // o.certificates) and whose signer's chain verifies under o.chain:
    // errc::verification for a signature, a digest or a chain that does not
    // verify, errc::malformed for bytes that do not read, errc::unsupported
    // for an algorithm the module does not have
    [[nodiscard]] SGCL_API expected<verified, error> verify(span<const byte> der, const verify_options& o) noexcept;

    [[nodiscard]] SGCL_API expected<verified, error> verify(span<const byte> der) noexcept;

    // The same of bytes that have an owner (a vector, a slice, a string): the
    // parse reads them where they lie; the span forms copy them once first
    // (the elements of the parse are views of the bytes)
    [[nodiscard]] inline expected<verified, error> verify(const req::declares<sgcl::family::bytes> auto& der, const verify_options& o) noexcept {
        return detail::verify_caught(slice<const byte>(der), nullptr, o);
    }

    [[nodiscard]] inline expected<verified, error> verify(const req::declares<sgcl::family::bytes> auto& der) noexcept {
        return detail::verify_caught(slice<const byte>(der), nullptr, verify_options());
    }

    // An expected of such an object, passed whole (verify(io::read_file(p))),
    // is taken as its value: read as the object is; without a value,
    // bad_expected_access<E> with the error's message, as verify(*e) throws
    // (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    [[nodiscard]] expected<verified, error> verify(const expected<B, E>& der, const verify_options& o) {
        return cms::verify(der.value(), o);
    }

    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    [[nodiscard]] expected<verified, error> verify(const expected<B, E>& der) {
        return cms::verify(der.value());
    }

    // A detached SignedData over the content given
    [[nodiscard]] SGCL_API expected<verified, error> verify_detached(span<const byte> der, span<const byte> content, const verify_options& o) noexcept;

    [[nodiscard]] SGCL_API expected<verified, error> verify_detached(span<const byte> der, span<const byte> content) noexcept;

    [[nodiscard]] inline expected<verified, error> verify_detached(const req::declares<sgcl::family::bytes> auto& der, span<const byte> content,
                                                                   const verify_options& o) noexcept {
        return detail::verify_caught(slice<const byte>(der), &content, o);
    }

    [[nodiscard]] inline expected<verified, error> verify_detached(const req::declares<sgcl::family::bytes> auto& der, span<const byte> content) noexcept {
        return detail::verify_caught(slice<const byte>(der), &content, verify_options());
    }

    // An expected of such an object, passed whole
    // (verify_detached(io::read_file(p), c)), is taken as its value: read as
    // the object is; without a value, bad_expected_access<E> with the error's
    // message, as verify_detached(*e, c) throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    [[nodiscard]] expected<verified, error> verify_detached(const expected<B, E>& der, span<const byte> content, const verify_options& o) {
        return cms::verify_detached(der.value(), content, o);
    }

    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    [[nodiscard]] expected<verified, error> verify_detached(const expected<B, E>& der, span<const byte> content) {
        return cms::verify_detached(der.value(), content);
    }

    // The content encrypted to the certificates' holders (ContentInfo, DER):
    // an RSA certificate by RSAES-OAEP with SHA-256, a P-256, P-384 or P-521
    // one by ephemeral-static ECDH; std::invalid_argument for no recipient
    // or a certificate of another key (Ed25519 encrypts nothing)
    SGCL_API vector<byte> encrypt(span<const byte> content, const x509::chain& recipients, const encrypt_options& o);

    SGCL_API vector<byte> encrypt(span<const byte> content, const x509::chain& recipients);

    namespace detail {
        SGCL_API expected<vector<byte>, error> decrypt(const slice<const byte>& der, const x509::certificate& me, const x509::signing_key& key);

        // The public forms' body: every failure as the module's error
        SGCL_API expected<vector<byte>, error> decrypt_caught(const slice<const byte>& der, const x509::certificate& me, const x509::signing_key& key) noexcept;
    }

    // The content of an EnvelopedData or AuthEnvelopedData (DER or BER) for
    // the recipient's certificate and key (of the typed keys,
    // pkcs12::signing_key): errc::invalid_key for no recipient of the
    // certificate, errc::authentication for a content that does not decrypt
    // or authenticate, errc::unsupported (named) for what the module does
    // not have, errc::malformed for bytes that do not read
    SGCL_API expected<vector<byte>, error> decrypt(span<const byte> der, const x509::certificate& recipient, const x509::signing_key& key) noexcept;

    // The same of bytes that have an owner, read where they lie (the span
    // form copies them once first)
    inline expected<vector<byte>, error> decrypt(const req::declares<sgcl::family::bytes> auto& der, const x509::certificate& recipient,
                                                const x509::signing_key& key) noexcept {
        return detail::decrypt_caught(slice<const byte>(der), recipient, key);
    }

    // An expected of such an object, passed whole (decrypt(io::read_file(p),
    // c, k)), is taken as its value: read as the object is; without a value,
    // bad_expected_access<E> with the error's message, as decrypt(*e, c, k)
    // throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    expected<vector<byte>, error> decrypt(const expected<B, E>& der, const x509::certificate& recipient, const x509::signing_key& key) {
        return cms::decrypt(der.value(), recipient, key);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::cms::sign_options) == 56);
    static_assert(alignof(sgcl::crypto::cms::sign_options) == 8);
    static_assert(sizeof(sgcl::crypto::cms::verify_options) == 136);
    static_assert(alignof(sgcl::crypto::cms::verify_options) == 8);
    static_assert(sizeof(sgcl::crypto::cms::verified) == 72);
    static_assert(alignof(sgcl::crypto::cms::verified) == 8);
    static_assert(sizeof(sgcl::crypto::cms::encrypt_options) == 1);
    static_assert(alignof(sgcl::crypto::cms::encrypt_options) == 1);
}
#endif
// ABI layout end
