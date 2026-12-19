//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstdint>

// The advanced electronic signatures of eIDAS, their shared model: CAdES
// (ETSI EN 319 122, on CMS: cades.h), XAdES (EN 319 132, on XML Signature:
// xades.h) and JAdES (TS 119 182-1, on JWS: jades.h), each at four levels —
// B-B (signed attributes binding the signer's certificate and the claimed
// time), B-T (a time-stamp over the signature: it existed then), B-LT (the
// certificates and the revocation data that validate it, inside it), B-LTA
// (archive time-stamps over all of it, renewed before their algorithms
// weaken). One set of options, one report for the three: the levels, the
// properties and their verification are the same model, only the encodings
// differ. Time-stamps come through a tsp::stamper and revocation data
// through a revocation_source: crypto has no network, and a TSA or a CRL of
// the program's own makes every level testable offline.
//
// Verification is a report, not ETSI EN 319 102-1's validation: every
// signature value and digest, the signing certificate's binding, the chain
// to the program's anchors at the proven time, every time-stamp, the
// revocation data of B-LT and the archive time-stamps of B-LTA are checked;
// signature policies, the EU trusted lists and the qualified status are not
// (the anchors are the program's decision). The implementation has not been
// through an independent audit.
namespace sgcl::inline v1::crypto::esig {
    // The level a signature is made at, or verifies at
    enum class level : uint8_t { b_b, b_t, b_lt, b_lta };

    // commitment-type-indication / CommitmentTypeIndication / srCms: ETSI TS
    // 119 172-1's six (1.2.840.113549.1.9.16.6.1 to .6)
    enum class commitment : uint8_t { none, proof_of_origin, proof_of_receipt, proof_of_delivery, proof_of_sender, proof_of_approval,
                                      proof_of_creation };

    // A signature policy (the explicit policy of the "EPES" forms): its OID,
    // the hash of the policy document, where the document is
    struct policy {
        string id;
        hash_id hash = hash_id::sha256;
        vector<byte> digest;
        string uri;
    };

    // Where the signature was made
    struct place {
        string street;
        string city;
        string postal_code;
        string region;
        string country;      // ISO 3166 alpha-2
    };

    // What level B-LT carries: the certificates, OCSP responses and CRLs that
    // validate the chains of the signer and of the TSAs
    struct validation_data {
        x509::chain certificates;
        vector<x509::ocsp_response> ocsp;
        vector<x509::revocation_list> crls;
    };

    // What fetches validation data for a chain (the certificate first): a
    // fetcher over the network, or the program's own
    using revocation_source = function<async::task<expected<validation_data, error>>(x509::chain)>;

    // How a signature is made (the XAdES-only fields last)
    struct sign_options {
        esig::level level = level::b_b;
        tsp::stamper timestamps;                 // from b_t: what gets the time-stamps (tsp::local_stamper, a TSA over HTTP)
        esig::revocation_source revocation;      // from b_lt: what fetches OCSP/CRLs (none: only `validation`)
        validation_data validation;              // from b_lt: data the program already holds, used before fetching
        x509::chain certificates;                // the signer's intermediates and root (B-LT carries the whole chain)
        optional<time::datetime> signing_time;   // the claimed time; nullopt: now
        hash_id hash = hash_id::sha256;          // the digests of the data and of the certificates (Ed25519 in CAdES: SHA-512)
        esig::commitment commitment = commitment::none;
        vector<string> roles;                    // claimed roles of the signer
        optional<esig::place> place;
        optional<esig::policy> policy;
        string content_type;                     // the data's MIME type (mime-type, DataObjectFormat, cty); empty: none written
        string id;                               // XAdES enveloped: the document element's ID (URI="#id"); empty: URI=""
        string insert_after;                     // XAdES enveloped: the child the Signature goes after; empty: last
    };

    // How a signature is verified
    struct verify_options {
        x509::verify_options chain;              // the signer's anchors and intermediates (the trusted lists are not read)
        x509::verify_options timestamps;         // the TSAs' anchors; no roots given: chain's
        optional<time::datetime> at;             // the time of the validation; nullopt: now
        esig::level require = level::b_b;        // a signature below this level: errc::verification
    };

    enum class timestamp_kind : uint8_t { content, signature, archive };

    // A time-stamp of a signature, verified
    struct timestamp {
        timestamp_kind kind = timestamp_kind::signature;
        time::datetime time;
        x509::chain tsa;
    };

    // What the verification of one signature established
    struct report {
        esig::level level = level::b_b;          // the highest level it verifies at
        x509::chain signer;                      // verified at proven_time when there is one, else at `at`
        optional<time::datetime> signing_time;   // claimed by the signer
        optional<time::datetime> proven_time;    // the earliest valid signature time-stamp's
        vector<esig::timestamp> timestamps;
        esig::commitment commitment = commitment::none;
        vector<string> roles;
        optional<esig::place> place;
        optional<esig::policy> policy;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::esig::policy) == 48);
    static_assert(alignof(sgcl::crypto::esig::policy) == 8);
    static_assert(sizeof(sgcl::crypto::esig::place) == 40);
    static_assert(alignof(sgcl::crypto::esig::place) == 8);
    static_assert(sizeof(sgcl::crypto::esig::validation_data) == 72);
    static_assert(alignof(sgcl::crypto::esig::validation_data) == 8);
    static_assert(sizeof(sgcl::crypto::esig::sign_options) == 352);
    static_assert(alignof(sgcl::crypto::esig::sign_options) == 8);
    static_assert(sizeof(sgcl::crypto::esig::verify_options) == 240);
    static_assert(alignof(sgcl::crypto::esig::verify_options) == 8);
    static_assert(sizeof(sgcl::crypto::esig::timestamp) == 48);
    static_assert(alignof(sgcl::crypto::esig::timestamp) == 8);
    static_assert(sizeof(sgcl::crypto::esig::report) == 240);
    static_assert(alignof(sgcl::crypto::esig::report) == 8);
}
#endif
// ABI layout end
