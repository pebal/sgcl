//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XAdES on any text (the seeds: the fixed PKI's signatures at every level,
// enveloped, detached and enveloping, esig_fixed.h). The input verified,
// and detached over a fixed content, under the fixed root at a fixed time:
// nothing crashes or reads out of bounds, what verifies names the fixed
// signer and covers nodes of the document, and raised to B-T with the fixed
// TSA it verifies at B-T or above. Then the input as a document: when it
// signs (XML with an end tag and no Signature), it verifies at B-T and its
// reference is the document element; and as data, signed enveloping, it
// comes back byte for byte.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/xades_fuzz.cpp 300
#include <tests/common/text_bytes.h>
#include <sgcl/core/box.h>
#include <sgcl/encoding/base64.h>
#include <tests/crypto/fuzz/esig_fixed.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;
    namespace xades = sgcl::crypto::xades;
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
            std::fprintf(stderr, "xades_fuzz: %s\n", what);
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
    if (auto v = xades::verify(text, trust)) {
        check(v->signatures.size() == 1 && same_key(v->signatures[0].signer[0], fixed->signer), "a signature verified by another signer than the fixed one");
        auto raised = xades::extend(text, stamped(*fixed));
        if (raised) {
            auto again = xades::verify(*raised, trust);
            check(again && int(again->signatures[0].level) >= int(esig::level::b_t), "a signature raised to B-T does not verify at B-T");
        }
    }
    (void)xades::verify_detached(text, text_bytes("esig fuzz content"), trust);
    if (auto s = xades::sign_enveloped(text, fixed->signer, fixed->key, stamped(*fixed))) {
        auto v = xades::verify(*s, trust);
        check(v && v->signatures[0].level == esig::level::b_t, "a signed document does not verify at B-T");
        check(v->references.size() == 1, "a signed document's reference is not the document element");
    }
    const span<const byte> input(reinterpret_cast<const byte*>(data), size);
    auto e = xades::sign_enveloping(input, fixed->signer, fixed->key);
    check(bool(e), "the input as data does not sign");
    auto v = xades::verify(*e, trust);
    check(v && v->references.size() == 1, "the input as data does not verify");
    auto back = encoding::base64::standard.decode(v->references[0].text());
    check(back && back->size() == size && (size == 0 || std::memcmp(back->data(), data, size) == 0), "the data does not come back");
    return 0;
}
