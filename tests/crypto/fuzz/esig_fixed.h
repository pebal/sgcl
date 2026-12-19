//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fixed PKI of the CAdES, JAdES and XAdES harnesses (cades_fuzz.cpp,
// jades_fuzz.cpp, xades_fuzz.cpp) and of the program that wrote their
// seeds: a CA, a signer and a TSA of fixed P-256 scalars, serials and
// validity, so that a seed signed and time-stamped with them chains to the
// same root in every run; the verification time fixed inside their
// validity, the TSA's time too.
#pragma once

#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/jades.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/xades.h>

namespace esig_fuzz {
    using namespace sgcl;
    namespace x509 = sgcl::crypto::x509;
    namespace esig = sgcl::crypto::esig;
    namespace tsp = sgcl::crypto::tsp;

    inline time::datetime at(int64_t seconds) {
        return time::datetime::from_unix(seconds, time::zone::utc());
    }

    struct Fixed {
        crypto::p256::private_key ca_key = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, CA..")).value();
        crypto::p256::private_key key = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, sig.")).value();
        crypto::p256::private_key tsa_key = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, TSA.")).value();
        x509::certificate ca = value_of(x509::create_certificate(
            {.serial_number = vector<byte>{byte(1)}, .common_name = "esig fuzz CA", .not_before = at(1700000000), .not_after = at(4000000000), .is_ca = true},
            ca_key));
        x509::certificate signer = value_of(x509::create_certificate(
            {.serial_number = vector<byte>{byte(2)}, .common_name = "esig fuzz signer", .not_before = at(1700000000), .not_after = at(4000000000)},
            key.public_key().to_pkix_der(), ca, ca_key));
        x509::certificate tsa = value_of(x509::create_certificate({.serial_number = vector<byte>{byte(3)}, .common_name = "esig fuzz TSA", .not_before = at(1700000000),
                                                          .not_after = at(4000000000), .ext_key_usages = {x509::ext_key_usage::time_stamping},
                                                          .critical_ext_key_usage = true},
                                                         tsa_key.public_key().to_pkix_der(), ca, ca_key));

        // The options the seeds were made with: every level from b_t on
        // time-stamped at a fixed time, the CA's empty CRL as B-LT's data
        esig::sign_options sign(esig::level l, const x509::revocation_list& crl) const {
            esig::sign_options o{.level = l, .timestamps = tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = at(1800000000)}),
                                 .certificates = {ca}, .signing_time = at(1800000000)};
            o.validation.crls.push_back(crl);
            return o;
        }

        esig::verify_options trust() const {
            esig::verify_options o;
            o.chain.roots = x509::certificate_pool();
            o.chain.roots->add(ca);
            o.at = at(1900000000);
            return o;
        }
    };
}
