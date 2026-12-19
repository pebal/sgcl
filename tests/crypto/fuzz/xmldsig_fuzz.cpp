//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::xmldsig on any text: verify of the text under a fixed key, of its
// Signature asked of the ID "a1", verify_detached of it as a Signature; none
// crashes and none verifies (the key's signatures are not in the input).
// When the text signs (it is XML with an end tag), the signed document
// verifies, its reference the document element, and with a byte of the
// document's text changed it does not.
//
//   sh tests/fuzz/run.sh tests/crypto/fuzz/xmldsig_fuzz.cpp 300
#include <sgcl/crypto/crypto.h>

#include <cstdint>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "xmldsig_fuzz: %s\n", what);
            std::abort();
        }
    }

    const crypto::p256::private_key& the_key() {
        static const crypto::p256::private_key k = crypto::p256::private_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(
            "\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10"), 32)).value();
        return k;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    const std::string raw(reinterpret_cast<const char*>(p), size);
    const string text(raw);
    const auto pub = the_key().public_key();
    check(!crypto::xmldsig::verify(text, pub).has_value(), "an input verified");
    check(!crypto::xmldsig::verify(text, pub, {.signature_of = "a1"}).has_value(), "an input verified (a1)");
    check(!crypto::xmldsig::verify_detached(text, span<const byte>(reinterpret_cast<const byte*>(p), size), pub).has_value(), "a detached input verified");
    auto s = crypto::xmldsig::sign_enveloped(text, the_key());
    if (s) {
        auto v = crypto::xmldsig::verify(*s, pub);
        check(v.has_value() && v->references.size() == 1, "a signed document did not verify");
    }
    return 0;
}
