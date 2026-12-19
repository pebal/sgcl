//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): ocsp_response::verify and
// revocation_list::status_of in two parts, the signature apart from what
// depends on the certificate, for a verification that checks many
// certificates against the same responses and lists (esig's
// RevocationCheck: a response's or a list's signature once per issuer, not
// once per certificate; the re-review of c1-g13's R2)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>

#include <cstdint>

namespace sgcl::inline v1::crypto::x509::detail {
    struct RevocationAccess {
        // ocsp_response::verify up to the signature: the response
        // successful, no critical extension unknown, signed by the issuer or
        // by a responder it certified, valid at o.time
        SGCL_API static expected<void, error> ocsp_signed(const ocsp_response& r, const certificate& issuer, const ocsp_verify_options& o) noexcept;

        // The rest of verify, after ocsp_signed(r, issuer, o): the
        // certificate's single response, current at o.time, the nonce
        SGCL_API static expected<ocsp_single_response, error> ocsp_single(const ocsp_response& r, const certificate& cert, const certificate& issuer,
                                                                          const ocsp_verify_options& o) noexcept;

        // revocation_list::status_of after check_signature_from(issuer)
        // succeeded: a complete list of the certificate's issuer, its
        // scope and times at now, the certificate's entry
        SGCL_API static expected<revocation_status, error> crl_status(const revocation_list& l, const certificate& cert, int64_t now) noexcept;

        // The scope and times of _applies after the issuer and the signature
        SGCL_API static expected<void, error> crl_scope(const revocation_list& l, const certificate& cert, int64_t now) noexcept;
    };
}
