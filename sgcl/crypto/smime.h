//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>

// S/MIME 4.0 (RFC 8551) over CMS: a MIME entity — its header fields, an
// empty line and its body, as bytes, what encoding::email writes and an
// IMAP server gives — signed into a multipart/signed (RFC 1847) with a
// detached signature, or encrypted into an application/pkcs7-mime of
// AuthEnvelopedData (or EnvelopedData), and back. Bytes rather than a
// parsed part: a signature covers the entity's bytes exactly as they were
// written, which a parse and a write again would not keep. Line ends are
// made CRLF (the canonical form of RFC 8551 3.1.1) before signing,
// encrypting and verifying.
namespace sgcl::inline v1::crypto::smime {
    // A MIME entity signed: the bytes of a multipart/signed (RFC 1847) of
    // the entity, made canonical (CRLF), and its detached SignedData
    // (application/pkcs7-signature), with MIME-Version: what goes below a
    // message's other header fields, or is the whole of a part. A key that
    // does not sign is the error, as cms::sign's (a token's failure,
    // errc::closed for a closed pkcs12 file's key)
    SGCL_API expected<vector<byte>, error> sign(span<const byte> entity, const x509::certificate& signer, const x509::signing_key& key,
                                                const cms::sign_options& o);

    SGCL_API expected<vector<byte>, error> sign(span<const byte> entity, const x509::certificate& signer, const x509::signing_key& key);

    // A signed entity verified: a multipart/signed (the first part's bytes
    // verified against its detached signature) or an application/pkcs7-mime
    // of signed-data. The content of the result is the signed entity
    // (canonical); errc::malformed for what is neither, the errors of
    // cms::verify otherwise
    [[nodiscard]] SGCL_API expected<cms::verified, error> verify(span<const byte> message, const cms::verify_options& o) noexcept;

    // A MIME entity encrypted to the certificates' holders: the bytes of an
    // application/pkcs7-mime (authEnveloped-data, or enveloped-data with
    // content_cipher::aes256_cbc), with MIME-Version
    SGCL_API vector<byte> encrypt(span<const byte> entity, const x509::chain& recipients, const cms::encrypt_options& o);

    SGCL_API vector<byte> encrypt(span<const byte> entity, const x509::chain& recipients);

    // The entity of an application/pkcs7-mime (enveloped-data or
    // authEnveloped-data) for the recipient's certificate and key:
    // errc::malformed for another entity, the errors of cms::decrypt otherwise
    SGCL_API expected<vector<byte>, error> decrypt(span<const byte> message, const x509::certificate& recipient, const x509::signing_key& key) noexcept;
}
