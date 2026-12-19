//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::cose and crypto::webauthn on any bytes: a COSE_Key read (and, when
// it reads, written and read back to itself), a COSE_Sign1 verified under a
// fixed key (never verifying), the input as a registration's and a login's
// JSON (never verifying), and the CBOR item lengths of the authenticator
// data's reader against what encoding::cbor reads: an item it measures as
// the whole input is read by encoding::cbor too, unless encoding refuses
// what the reader passes over (text that is not UTF-8, duplicate keys).
// The input as a payload: its COSE_Sign1 (Ed25519 and ES256, the message
// written in one pass, the Sig_structure hashed where the payload lies)
// reads with encoding::cbor as [protected, {}, the input, signature] under
// tag 18, its signature verifies over the Sig_structure encoding::cbor
// writes (the oracle of its heads, of every length), and verify_sign1
// gives the input back; with external data the same, and refused without it.
//
//   sh tests/fuzz/run.sh tests/crypto/fuzz/webauthn_fuzz.cpp 300
#include <sgcl/crypto/crypto.h>
#include <tests/encoding/document_values.h>
#include <src/crypto/detail/webauthn.h>   // the parsing of webauthn read (the library's, DESIGN 571)

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "webauthn_fuzz: %s\n", what);
            std::abort();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    const span<const byte> data(reinterpret_cast<const byte*>(p), size);
    if (auto k = crypto::cose::key::parse(data)) {
        auto again = crypto::cose::key::parse(k->to_bytes());
        check(again.has_value() && *again == *k, "a COSE key written and read back differs");
    }
    static const crypto::cose::key fixed(crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(
        "0123456789abcdef0123456789abcdef"), 32)).value().public_key());
    check(!crypto::cose::verify_sign1(data, fixed).has_value(), "an input verified as COSE_Sign1");
    {
        using encoding::cbor;
        static const auto ed = crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>("0123456789abcdef0123456789abcdef"), 32))
                                   .value();
        static const auto ec = crypto::p256::private_key::generate();
        static const crypto::cose::key ec_key(ec.public_key());
        const unsigned char aad[3] = {1, 2, 3};
        const span<const byte> ext(reinterpret_cast<const byte*>(aad), size % 2 ? 3 : 0);
        for (int kind = 0; kind < 2; ++kind) {
            const auto m = kind == 0 ? crypto::cose::sign1(data, ed, ext) : crypto::cose::sign1(data, ec, ext);
            const crypto::cose::key& k = kind == 0 ? fixed : ec_key;
            auto c = cbor::parse(m);
            check(c && c->is_tag() && c->tag() == 18, "a COSE_Sign1 that is not tag 18");
            const cbor a = c->content();
            check(a.is_array() && a.size() == 4 && a[0].is_bytes() && a[1].is_map() && a[1].size() == 0 && a[2].is_bytes() && a[3].is_bytes(),
                  "a COSE_Sign1 that is not [protected, {}, payload, signature]");
            const auto payload = *exact_bytes(a[2]);
            check(payload.size() == size && (size == 0 || std::memcmp(payload.data(), p, size) == 0), "a COSE_Sign1 whose payload is not the input");
            const auto tbs = cbor::array({cbor("Signature1"), cbor::bytes(*exact_bytes(a[0])), cbor::bytes(ext), cbor::bytes(data)}).to_bytes(cbor::deterministic);
            check(k.verify(tbs, *exact_bytes(a[3])), "a COSE_Sign1 whose signature is not over the Sig_structure cbor writes");
            auto back = crypto::cose::verify_sign1(m, k, ext);
            check(back && back->size() == size && (size == 0 || std::memcmp(back->data(), p, size) == 0), "a COSE_Sign1 that does not verify back to the input");
            if (!ext.empty()) {
                check(!crypto::cose::verify_sign1(m, k).has_value(), "a COSE_Sign1 verified without its external data");
            }
        }
    }
    const string json(std::string(reinterpret_cast<const char*>(p), size));
    const crypto::webauthn::relying_party rp{"example.com", "Example", vector<string>{"https://example.com"}};
    const unsigned char challenge[32] = {};
    const span<const byte> ch(reinterpret_cast<const byte*>(challenge), 32);
    (void)crypto::webauthn::verify_registration(rp, json, ch);
    const crypto::webauthn::credential stored{vector<byte>(), fixed};
    check(!crypto::webauthn::verify_authentication(rp, json, ch, stored).has_value(), "an input verified as a login");
    (void)crypto::webauthn::credential_id(json);
    const size_t n = crypto::webauthn::detail::cbor_size(reinterpret_cast<const unsigned char*>(p), size);
    check(n <= size, "an item longer than the input");
    // the input as authenticator data, from a std::vector of exactly its
    // size (the JSON above reaches this reader only through a managed copy,
    // past whose end ASan sees nothing)
    const crypto::webauthn::detail::Bytes auth(p, p + size);
    (void)crypto::webauthn::detail::read_auth_data(auth);
    return 0;
}
