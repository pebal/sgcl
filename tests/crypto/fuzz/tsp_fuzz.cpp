//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// RFC 3161 time-stamps on any bytes (the seeds: OpenSSL's requests and
// responses, the module's tokens). The input as a TimeStampResp, verified
// against a fixed request and root; as a TimeStampToken, verified; as a
// TimeStampReq: a request read writes back to bytes that read to the same
// fields (read(write(x)) == x), and a fixed TSA's respond() answers it with
// a response that reads, whose token, when granted, verifies for the request
// under the TSA's root. Nothing crashes or reads out of bounds.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/tsp_fuzz.cpp 300
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/fuzz/input.h>
#include <sgcl/core/box.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/tsp.h>

#include <cstdio>
#include <cstdlib>

namespace {
    using namespace sgcl;
    namespace tsp = sgcl::crypto::tsp;
    namespace x509 = sgcl::crypto::x509;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "tsp_fuzz: %s\n", what);
            std::abort();
        }
    }

    struct Fixed {
        crypto::p256::private_key ca_key = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, CA..")).value();
        crypto::p256::private_key key = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, TSA.")).value();
        x509::certificate ca = value_of(x509::create_certificate({.common_name = "fuzz CA", .is_ca = true}, ca_key));
        x509::certificate tsa = value_of(x509::create_certificate(
            {.common_name = "fuzz TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
            key.public_key().to_pkix_der(), ca, ca_key));
        tsp::request request = tsp::request(text_bytes("fuzz"));
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const box<Fixed> fixed(std::in_place);
    const span<const byte> input(reinterpret_cast<const byte*>(data), size);
    // the forms that keep (they parse through asn1::parse) read a slice of a
    // buffer of exactly the input's size (DESIGN 826, 832)
    const sgcl_fuzz::exact exact(data, size);
    const slice<const byte> owned = exact.bytes();
    tsp::verify_options trust;
    trust.chain.roots = x509::certificate_pool();
    trust.chain.roots->add(fixed->ca);
    if (auto r = tsp::response::parse(owned)) {
        (void)r->status_text();
        (void)r->verify(fixed->request, trust);
    }
    if (auto t = tsp::token::parse(input)) {
        (void)t->verify(text_bytes("fuzz"), trust);
        check(t->raw().size() == size, "a token's raw bytes are not the input");
    }
    if (auto q = tsp::request::parse(owned)) {
        auto again = tsp::request::parse(q->to_der());
        check(bool(again), "a request written does not read");
        check(again->hash() == q->hash() && again->digest() == q->digest() && again->nonce() == q->nonce() && again->policy() == q->policy() &&
                  again->certificate_requested() == q->certificate_requested(),
              "a request reads back to other fields");
    }
    auto answer = tsp::response::parse(value_of(tsp::respond(input, fixed->tsa, fixed->key, {.policy = "1.3.6.1.4.1.99999.1"})));
    check(bool(answer), "a response of respond() does not read");
    if (answer->status() == tsp::status::granted) {
        auto q = tsp::request::parse(owned);
        check(bool(q), "a request granted that does not read");
        auto o = trust;
        o.certificates.push_back(fixed->tsa);
        check(bool(answer->verify(*q, o)), "a token granted does not verify for its request");
    }
    return 0;
}
