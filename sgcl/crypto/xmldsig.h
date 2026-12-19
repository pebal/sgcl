//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>

#include <cstddef>

// XML Signature (XML Signature Syntax and Processing 1.1, W3C), the part
// SAML 2.0, WS-Security and e-invoices use: an enveloped signature (the
// Signature an element of the document it signs) and a detached one (the
// Signature beside data kept elsewhere), RSA-SHA256 (RFC 6931 §2.3.2) and
// ECDSA-SHA256 on P-256 (RFC 4051: r ‖ s), SHA-256 digests, Exclusive XML
// Canonicalization for what is signed (C14N 1.0 and 1.1 accepted when a
// signature names them), on encoding::xml's canonical().
//
// verify does not say "the document is signed": it gives the nodes the
// signature covers, and a program reads those and nothing else. The attacks
// on XML signatures (signature wrapping) leave a valid signature over one
// element and put another where the program looks; refused here besides:
// an ID two elements carry, an enveloped signature outside its reference, a
// reference outside the document, a transform other than the enveloped one
// and one canonicalization, SHA-1. The key is the program's: KeyInfo is
// written for the verifier's choice and never trusted by verify. URI=""
// is the whole document (§4.4.3.3: its nodes but the comments): the
// processing instructions before and after the document element are
// signed with it.
namespace sgcl::inline v1::crypto::xmldsig {
    // What sign_enveloped and sign_detached write besides the signature
    struct sign_options {
        string id;                                  // sign_enveloped: the document element's ID, the Reference URI="#id"; empty: URI="" (the whole document)
        string insert_after;                        // sign_enveloped: the local name of the document element's child the Signature goes after (SAML: "Issuer"); empty: its last child
        optional<x509::certificate> certificate;    // KeyInfo's X509Certificate, for a verifier to choose a key by
    };

    // What verify checks
    struct verify_options {
        string signature_of;                                            // the ID of the element whose Signature child is checked; empty: the document element's
        vector<string> id_attributes = vector<string>{"ID", "Id", "id"};   // the attributes an element's ID is read from
        size_t max_references = 16;                                     // more References in one SignedInfo: errc::unsupported
    };

    // What a verification establishes: the document as parsed, its
    // Signature element, and per Reference the node it covers (the element
    // its URI names, the document element for URI=""). Read these nodes,
    // not the document by a path of the program's own
    struct verified {
        encoding::xml document;
        encoding::xml signature;
        vector<encoding::xml> references;
    };

    // The document with an enveloped signature: a ds:Signature inserted
    // into its bytes as the document element's last child (or after the
    // child o.insert_after names), over the whole document (URI="": the
    // document element and the instructions around it) or over the
    // document element ("#id" with o.id), with the enveloped transform and
    // Exclusive C14N; a document element that holds a Signature already is
    // refused
    SGCL_API expected<string, error> sign_enveloped(const string& document, const rsa::private_key& key, const sign_options& o = {});

    SGCL_API expected<string, error> sign_enveloped(const string& document, const p256::private_key& key, const sign_options& o = {});

    // A detached ds:Signature over data kept elsewhere, its Reference
    // URI=uri, the octets digested as they are
    SGCL_API string sign_detached(span<const byte> data, string_view uri, const rsa::private_key& key, const sign_options& o = {});

    SGCL_API string sign_detached(span<const byte> data, string_view uri, const p256::private_key& key, const sign_options& o = {});

    // The Signature child of the document element (or of the element of
    // the ID o.signature_of) verified under key: its SignedInfo's signature,
    // then each Reference's digest. The nodes the References cover are what
    // the program reads
    [[nodiscard]] SGCL_API expected<verified, error> verify(const string& document, const rsa::public_key& key, const verify_options& o = {});

    [[nodiscard]] SGCL_API expected<verified, error> verify(const string& document, const p256::public_key& key, const verify_options& o = {});

    // Under the key of signer, a certificate the program trusts (verified
    // by x509 or pinned): KeyInfo's certificate is not looked at
    [[nodiscard]] SGCL_API expected<verified, error> verify(const string& document, const x509::certificate& signer, const verify_options& o = {});

    // A detached Signature over data
    [[nodiscard]] SGCL_API expected<void, error> verify_detached(string_view signature, span<const byte> data, const rsa::public_key& key);

    [[nodiscard]] SGCL_API expected<void, error> verify_detached(string_view signature, span<const byte> data, const p256::public_key& key);

    [[nodiscard]] SGCL_API expected<void, error> verify_detached(string_view signature, span<const byte> data, const x509::certificate& signer);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::xmldsig::sign_options) == 32);
    static_assert(alignof(sgcl::crypto::xmldsig::sign_options) == 8);
    static_assert(sizeof(sgcl::crypto::xmldsig::verify_options) == 40);
    static_assert(alignof(sgcl::crypto::xmldsig::verify_options) == 8);
    static_assert(sizeof(sgcl::crypto::xmldsig::verified) == 40);
    static_assert(alignof(sgcl::crypto::xmldsig::verified) == 8);
}
#endif
// ABI layout end
