//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The values a PKCS #11 module hands back, decoded (src/crypto/pkcs11_state.h):
// a module is trusted code, but its bytes are parsed. On any input: the key
// kind of CKA_KEY_TYPE and CKA_EC_PARAMS, CKA_EC_POINT in its two forms (the
// point found has the size asked), the SubjectPublicKeyInfo of RSA's modulus
// and exponent and of a point (one made reads back as a public key), an
// ECDSA signature of r || s made DER (r and s read back from it), and the
// input as an RFC 7512 URI. Nothing crashes or reads out of bounds.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/pkcs11_attr_fuzz.cpp 300
#include <src/crypto/pkcs11_state.h>
#include <sgcl/encoding/asn1.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace d = sgcl::crypto::pkcs11::detail;
    namespace ck = sgcl::crypto::detail::ck;
    namespace x509 = sgcl::crypto::x509;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "pkcs11_attr_fuzz: %s\n", what);
            std::abort();
        }
    }

    // A big-endian magnitude without its leading zeros
    std::vector<uint8_t> stripped(const uint8_t* p, size_t n) {
        while (n > 0 && *p == 0) {
            ++p;
            --n;
        }
        return std::vector<uint8_t>(p, p + n);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::vector<uint8_t> in(data, data + size);
    // kinds
    for (ck::KEY_TYPE t : {ck::K_RSA, ck::K_EC, ck::K_EC_EDWARDS, ck::KEY_TYPE(0x1F)}) {
        (void)d::kind_of(t, in);
    }
    // points of every size a key has
    for (size_t n : {size_t(32), size_t(65), size_t(97), size_t(133)}) {
        if (auto p = d::ec_point_of(in, n)) {
            check(p->size() == n, "a point of another size than asked");
        }
    }
    // keys: the input split into a modulus and an exponent, and as a point
    if (size >= 2) {
        const size_t cut = data[0] % size;
        const std::vector<uint8_t> modulus(data + 1, data + 1 + (cut > 0 ? cut - 1 : 0));
        const std::vector<uint8_t> exponent(data + cut, data + size);
        for (auto k : {x509::key_kind::rsa, x509::key_kind::p256, x509::key_kind::p384, x509::key_kind::p521, x509::key_kind::ed25519}) {
            auto spki = d::spki_of(k, modulus, exponent, in);
            if (!spki.empty()) {
                auto pub = d::public_key_of_spki(spki);
                check(bool(pub) && pub->kind() == k, "a SubjectPublicKeyInfo made does not read back as its kind");
            }
        }
    }
    // r || s to DER and back
    if (size >= 2 && size % 2 == 0 && size <= 132) {
        auto der = d::ecdsa_der_of_raw(data, size);
        auto e = encoding::asn1::parse(der);
        check(bool(e) && e->size() == 2, "an ECDSA signature made that is not two INTEGERs");
        check((*e)[0].is(encoding::asn1::type::integer) && (*e)[1].is(encoding::asn1::type::integer), "an ECDSA signature made whose parts are not INTEGERs");
        const auto r = (*e)[0].content();
        const auto s = (*e)[1].content();
        check(!r.empty() && !s.empty() && (uint8_t(r[0]) & 0x80) == 0 && (uint8_t(s[0]) & 0x80) == 0, "an ECDSA signature made of a negative or empty INTEGER");
        auto rr = stripped(reinterpret_cast<const uint8_t*>(r.data()), r.size());
        auto ss = stripped(reinterpret_cast<const uint8_t*>(s.data()), s.size());
        check(rr == stripped(data, size / 2) && ss == stripped(data + size / 2, size / 2), "r and s read back as other numbers");
    }
    // the input as a URI
    d::Uri u;
    (void)d::parse_uri(std::string_view(reinterpret_cast<const char*>(data), size), u);
    return 0;
}
