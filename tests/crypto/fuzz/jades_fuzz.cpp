//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JAdES on any text (the seeds: the fixed PKI's signatures at every level,
// compact and flattened, attached and detached, esig_fixed.h). The input
// verified, attached and detached over a fixed payload, under the fixed
// root at a fixed time: nothing crashes or reads out of bounds, what
// verifies names the fixed signer, and raised to B-T with the fixed TSA it
// verifies at B-T or above. Then the input as payload: signed at B-T and
// verified, it comes back byte for byte.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/jades_fuzz.cpp 300
#include <tests/common/text_bytes.h>
#include <sgcl/core/box.h>
#include <tests/crypto/fuzz/esig_fixed.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;
    namespace jades = sgcl::crypto::jades;
    namespace esig = sgcl::crypto::esig;
    namespace x509 = sgcl::crypto::x509;

    // The fixed signer's key (its certificate's bytes differ from run to run:
    // the CA's ECDSA signature over it is randomized)
    bool same_key(const x509::certificate& a, const x509::certificate& b) {
        const auto x = a.raw_subject_public_key_info(), y = b.raw_subject_public_key_info();
        return x.size() == y.size() && std::memcmp(x.data(), y.data(), x.size()) == 0 && a.subject().common_name() == b.subject().common_name();
    }

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "jades_fuzz: %s\n", what);
            std::abort();
        }
    }

    esig::sign_options stamped(const esig_fuzz::Fixed& f) {
        esig::sign_options o{.level = esig::level::b_t,
                             .timestamps = crypto::tsp::local_stamper(f.tsa, f.tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = esig_fuzz::at(1800000000)}),
                             .certificates = {f.ca}, .signing_time = esig_fuzz::at(1800000000)};
        return o;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const box<esig_fuzz::Fixed> fixed(std::in_place);
    const string text(std::string_view(reinterpret_cast<const char*>(data), size));
    const auto trust = fixed->trust();
    if (auto v = jades::verify(text, trust)) {
        for (const auto& r : v->signatures) {
            check(same_key(r.signer[0], fixed->signer), "a signature verified by another signer than the fixed one");
        }
        if (v->signatures.size() == 1) {
            auto raised = jades::extend(text, stamped(*fixed));
            if (raised) {
                auto again = jades::verify(*raised, trust);
                check(again && int(again->signatures[0].level) >= int(esig::level::b_t), "a signature raised to B-T does not verify at B-T");
            }
        }
    }
    (void)jades::verify_detached(text, text_bytes("esig fuzz content"), trust);
    const span<const byte> input(reinterpret_cast<const byte*>(data), size);
    auto s = jades::sign(input, fixed->signer, fixed->key, stamped(*fixed));
    check(bool(s), "the input as payload does not sign");
    // an empty payload is attached in the JSON serialization of B-T (its
    // "payload" member), detached in a compact one (RFC 7515 Appendix F)
    auto v = jades::verify(*s, trust);
    if (!v && size == 0) {
        v = jades::verify_detached(*s, input, trust);
    }
    check(v && v->signatures[0].level == esig::level::b_t, "the input as payload does not verify at B-T");
    check(v->payload.size() == size && (size == 0 || std::memcmp(v->payload.data(), data, size) == 0), "the payload does not come back");
    return 0;
}
