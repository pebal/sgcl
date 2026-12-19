//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/crypto/x509.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::x509::detail {
    struct CertData {
        vector<byte> raw;
        size_t tbs_at = 0, tbs_size = 0;
        size_t issuer_at = 0, issuer_size = 0;
        size_t subject_at = 0, subject_size = 0;
        size_t spki_at = 0, spki_size = 0;
        size_t san_at = 0, san_size = 0;   // the SAN's extnValue, for the loop check of a chain

        int version = 1;
        vector<byte> serial;
        signature_algorithm sig_algorithm = signature_algorithm::unknown;
        string sig_algorithm_oid;
        vector<byte> signature;
        bool signature_whole = true;       // the BIT STRING had no unused bits
        name issuer, subject;
        int64_t not_before = 0, not_after = 0;
        public_key key;
        string key_error;                  // why the key is none, for a known algorithm

        vector<extension> extensions;
        bool basic_constraints_valid = false;
        bool is_ca = false;
        int64_t max_path_len = -1;         // -1: no pathLenConstraint
        bool has_key_usage = false;
        uint16_t key_usage_bits = 0;
        vector<ext_key_usage> ext_key_usages;
        vector<string> unknown_ext_key_usages;
        bool has_san = false;
        vector<string> dns_names, email_addresses, uris;
        vector<ip_address> ip_addresses;
        vector<byte> authority_key_id, subject_key_id;
        bool has_name_constraints = false;
        vector<string> permitted_dns, excluded_dns, permitted_email, excluded_email, permitted_uri, excluded_uri;
        vector<ip_range> permitted_ip, excluded_ip;
        vector<string> policies;
        vector<string> unhandled_critical;
        vector<string> ocsp_servers, issuing_certificate_urls;   // authorityInfoAccess: id-ad-ocsp, id-ad-caIssuers
        vector<string> crl_distribution_points;                  // the URIs of the fullNames of cRLDistributionPoints
        bool must_staple = false;                                // the TLS feature status_request (RFC 7633)

        SGCL_INLINE_HOT slice<const byte> range(size_t at, size_t n) const noexcept {
            return raw.as_slice().subslice(at, n);
        }

        SGCL_INLINE_HOT const unsigned char* bytes_at(size_t at) const noexcept {
            return reinterpret_cast<const unsigned char*>(raw.data()) + at;
        }
    };
}
