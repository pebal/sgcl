//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// CAdES on any bytes (the seeds: the fixed PKI's signatures at every level,
// attached and detached, esig_fixed.h). The input verified, attached and
// detached over a fixed content, under the fixed root at a fixed time:
// nothing crashes or reads out of bounds, what verifies names the fixed
// signer, and raised to B-T with the fixed TSA it verifies at B-T or above.
// Then the input as content: signed at B-T and verified, it comes back
// byte for byte.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/cades_fuzz.cpp 300
#include <tests/common/text_bytes.h>
#include <tests/fuzz/input.h>
#include <sgcl/core/box.h>
#include <tests/crypto/fuzz/esig_fixed.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;
    namespace cades = sgcl::crypto::cades;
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
            std::fprintf(stderr, "cades_fuzz: %s\n", what);
            std::abort();
        }
    }

    // B-T's options: the fixed TSA, no CRL needed
    esig::sign_options stamped(const esig_fuzz::Fixed& f) {
        esig::sign_options o{.level = esig::level::b_t,
                             .timestamps = crypto::tsp::local_stamper(f.tsa, f.tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = esig_fuzz::at(1800000000)}),
                             .certificates = {f.ca}, .signing_time = esig_fuzz::at(1800000000)};
        return o;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const box<esig_fuzz::Fixed> fixed(std::in_place);
    const span<const byte> input(reinterpret_cast<const byte*>(data), size);
    // the forms that keep (they parse through asn1::parse) read a slice of a
    // buffer of exactly the input's size (DESIGN 826, 832)
    const sgcl_fuzz::exact exact(data, size);
    const slice<const byte> owned = exact.bytes();
    const auto trust = fixed->trust();
    if (auto v = cades::verify(owned, trust)) {
        check(!v->signatures.empty() && same_key(v->signatures[0].signer[0], fixed->signer), "a signature verified by another signer than the fixed one");
        auto raised = cades::extend(input, stamped(*fixed));
        if (raised) {
            auto again = cades::verify(*raised, trust);
            check(again && int(again->signatures[0].level) >= int(esig::level::b_t), "a signature raised to B-T does not verify at B-T");
        }
    }
    (void)cades::verify_detached(owned, text_bytes("esig fuzz content"), trust);
    auto s = cades::sign(input, fixed->signer, fixed->key, stamped(*fixed));
    check(bool(s), "the input as content does not sign");
    auto v = cades::verify(*s, trust);
    check(v && v->signatures[0].level == esig::level::b_t, "the input as content does not verify at B-T");
    check(v->content.size() == size && (size == 0 || std::memcmp(v->content.data(), data, size) == 0), "the content does not come back");
    return 0;
}
