//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>

// XAdES baseline signatures (ETSI EN 319 132-1 §6, the levels B-B, B-T,
// B-LT, B-LTA) on XML Signature: a ds:Signature with a Reference to the
// data and one to the SignedProperties (Type ...#SignedProperties), the
// signer's certificate (and o.certificates) in KeyInfo, a ds:Object with the
// QualifyingProperties: SigningTime, SigningCertificateV2, the
// SignaturePolicyIdentifier, SignatureProductionPlaceV2 and SignerRoleV2 the
// options ask for, a DataObjectFormat per data reference,
// CommitmentTypeIndication; then the unsigned SignatureTimeStamp over the
// canonical SignatureValue (B-T), CertificateValues, RevocationValues and
// AnyValidationData (B-LT), and xades141:ArchiveTimeStamp (B-LTA).
// Exclusive canonicalization throughout, the digests o.hash's, the
// signature method the key's (RSA-SHA256, ECDSA-SHA256/384/512 as r || s,
// Ed25519 of RFC 9231). esig.h has the options and the report.
//
// verify gives the nodes the data references cover, as xmldsig::verify
// does: a program reads those, never the document by a path of its own
// (signature wrapping).
namespace sgcl::inline v1::crypto::xades {
    // What a verification gives
    struct verified {
        vector<esig::report> signatures;         // one: the Signature checked
        encoding::xml document;                  // as parsed
        encoding::xml signature;                 // the ds:Signature element
        vector<encoding::xml> references;        // the nodes the data references cover (the document element for URI="")
    };

    // The document with an enveloped XAdES signature: the ds:Signature the
    // document element's last child (after the child o.insert_after names),
    // over the whole document (URI="") or the document element (o.id:
    // URI="#id"). errc::malformed for text that is not XML or a document
    // element that is a Signature or holds one already; std::invalid_argument for a
    // certificate of another key, a level of b_t or above without
    // o.timestamps
    SGCL_API expected<string, error> sign_enveloped(const string& document, const x509::certificate& signer, const x509::signing_key& key,
                                                    const esig::sign_options& o = {});

    // A ds:Signature over data kept elsewhere, its Reference URI=uri, the
    // octets digested as they are
    SGCL_API expected<string, error> sign_detached(span<const byte> data, const string& uri, const x509::certificate& signer,
                                                   const x509::signing_key& key, const esig::sign_options& o = {});

    // A ds:Signature that holds the data: base64 in a ds:Object, its
    // Reference with the base64 transform (the octets digested as given)
    SGCL_API expected<string, error> sign_enveloping(span<const byte> data, const x509::certificate& signer, const x509::signing_key& key,
                                                     const esig::sign_options& o = {});

    SGCL_API async::task<expected<string, error>> async_sign_enveloped(string document, x509::certificate signer, x509::signing_key key,
                                                                       esig::sign_options o) noexcept;

    SGCL_API async::task<expected<string, error>> async_sign_detached(vector<byte> data, string uri, x509::certificate signer, x509::signing_key key,
                                                                      esig::sign_options o) noexcept;

    SGCL_API async::task<expected<string, error>> async_sign_enveloping(vector<byte> data, x509::certificate signer, x509::signing_key key,
                                                                        esig::sign_options o) noexcept;

    // The signed document (or the signature of sign_detached with its data)
    // raised to o.level: the unsigned properties missing added
    SGCL_API expected<string, error> extend(const string& signed_document, const esig::sign_options& o);

    SGCL_API expected<string, error> extend_detached(const string& signature, span<const byte> data, const esig::sign_options& o);

    SGCL_API async::task<expected<string, error>> async_extend(string signed_document, esig::sign_options o) noexcept;

    // The Signature verified (the document element when it is one, else its
    // ds:Signature child) and the level it reaches: errc::verification for
    // what does not verify or a level below o.require, errc::malformed for
    // text that does not read, errc::unsupported for an algorithm or a
    // transform the module does not take
    [[nodiscard]] SGCL_API expected<verified, error> verify(const string& document, const esig::verify_options& o = {});

    // A detached signature over data
    [[nodiscard]] SGCL_API expected<verified, error> verify_detached(const string& signature, span<const byte> data,
                                                                     const esig::verify_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::xades::verified) == 64);
    static_assert(alignof(sgcl::crypto::xades::verified) == 8);
}
#endif
// ABI layout end
