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
#include <sgcl/encoding/json.h>

// JAdES baseline signatures (ETSI TS 119 182-1 §6, the levels B-B, B-T, B-LT,
// B-LTA) on JWS (RFC 7515): the protected header's alg, x5t#S256, x5c, iat
// (the claimed signing time), cty and the JAdES parameters the options ask
// for (srCms, sigPl, srAts, sigPId); the unprotected etsiU array of B-T
// (sigTst over the signature value), B-LT (the validation data, anyValData)
// and B-LTA (arcTst over the payload, the header, the signature and the
// etsiU elements before it), each element base64url-encoded (no JSON
// canonicalization needed). B-B is the JWS Compact Serialization, a level
// with etsiU the flattened JWS JSON Serialization. A detached signature
// leaves the payload out (RFC 7515 Appendix F). esig.h has the options and
// the report.
namespace sgcl::inline v1::crypto::jades {
    // What a verification gives
    struct verified {
        vector<esig::report> signatures;         // one per signature (a general JSON serialization may hold several)
        vector<byte> payload;                    // the payload (the detached one as given)
        encoding::json header;                   // the first signature's protected header
    };

    // A JAdES signature of the payload at o.level, as text. The key of any
    // kind x509::signing_key takes (ES256/384/512, RS256, EdDSA by its
    // kind). std::invalid_argument for a certificate of another key, a level
    // of b_t or above without o.timestamps
    SGCL_API expected<string, error> sign(span<const byte> payload, const x509::certificate& signer, const x509::signing_key& key,
                                          const esig::sign_options& o = {});

    // The same, the payload left out of the serialization
    SGCL_API expected<string, error> sign_detached(span<const byte> payload, const x509::certificate& signer, const x509::signing_key& key,
                                                   const esig::sign_options& o = {});

    SGCL_API async::task<expected<string, error>> async_sign(vector<byte> payload, x509::certificate signer, x509::signing_key key,
                                                             esig::sign_options o) noexcept;

    SGCL_API async::task<expected<string, error>> async_sign_detached(vector<byte> payload, x509::certificate signer, x509::signing_key key,
                                                                      esig::sign_options o) noexcept;

    // The signature raised to o.level (the etsiU elements missing added); a
    // detached one needs its payload for b_lta
    SGCL_API expected<string, error> extend(const string& signature, const esig::sign_options& o);

    SGCL_API expected<string, error> extend_detached(const string& signature, span<const byte> payload, const esig::sign_options& o);

    SGCL_API async::task<expected<string, error>> async_extend(string signature, esig::sign_options o) noexcept;

    // Every signature verified and the level it reaches (compact, flattened
    // or general serialization): errc::verification for what does not
    // verify or a level below o.require, errc::malformed for text that does
    // not read, errc::unsupported for an alg or a critical parameter the
    // module does not take
    [[nodiscard]] SGCL_API expected<verified, error> verify(string_view signature, const esig::verify_options& o = {});

    [[nodiscard]] SGCL_API expected<verified, error> verify_detached(string_view signature, span<const byte> payload,
                                                                     const esig::verify_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::jades::verified) == 72);
    static_assert(alignof(sgcl::crypto::jades::verified) == 8);
}
#endif
// ABI layout end
