//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenPGP's armor (RFC 9580 §6) and cleartext framework (§7) on any bytes:
// the input as armored text read by every reader (keyring, message, stream,
// cleartext signature: no crash, nothing verifies); the input's bytes as a
// cleartext document signed and verified (dash-escaping and trailing white
// space as §7 has them), as a message armored and read back whole and as a
// stream, the armor with CRLF line endings too.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/openpgp_armor_fuzz.cpp 60
#include <sgcl/crypto/openpgp.h>
#include <sgcl/io/stream.h>
#include <tests/fuzz/memory.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;
    namespace pgp = sgcl::crypto::openpgp;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "openpgp_armor_fuzz: %s\n", what);
            std::abort();
        }
    }

    // verify_message's verifications, or one not valid for its error
    vector<pgp::verification> signed_message(span<const byte> m, const vector<pgp::certificate>& c) {
        auto r = pgp::verify_message(m, c);
        if (!r) {
            vector<pgp::verification> v;
            v.push_back(pgp::verification{});
            return v;
        }
        return r->signatures;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const span<const byte> d(reinterpret_cast<const byte*>(data), size);
    (void)pgp::certificate::parse_all(d);
    pgp::key_options o;
    auto key = pgp::secret_key::generate(o);
    vector<pgp::secret_key> keys;
    keys.push_back(key.clone());
    vector<pgp::certificate> certs;
    certs.push_back(key.public_certificate());
    check(!pgp::decrypt(d, keys), "armored text decrypted to a fresh key");
    {
        io::buffer in(d), out;
        check(!pgp::decrypt_stream(in, out, keys), "an armored stream decrypted to a fresh key");
    }
    for (const auto& v : signed_message(d, certs)) {
        check(!v.valid, "a cleartext message verified that the key did not sign");
    }
    // the bytes as a cleartext-signed document
    pgp::sign_options so;
    so.as = pgp::sign_options::form::cleartext;
    auto clear = pgp::sign(d, key, so);
    auto v = signed_message(clear, certs);
    check(v.size() == 1 && v[0].valid, "a cleartext signature does not verify");
    // the bytes inline-signed: verify_message gives them back exactly
    pgp::sign_options io;
    io.as = pgp::sign_options::form::inline_;
    auto signed_inline = pgp::verify_message(pgp::sign(d, key, io), certs);
    check(signed_inline && signed_inline->signatures.size() == 1 && signed_inline->signatures[0].valid && signed_inline->data.size() == size &&
              (size == 0 || std::memcmp(signed_inline->data.data(), data, size) == 0),
          "an inline-signed message does not give back its data");
    // an armored message, and the same with CRLF line endings
    auto m = pgp::encrypt(d, certs);
    check(m.has_value(), "data does not encrypt");
    std::string crlf;
    for (auto b : *m) {
        if (char(b) == '\n') {
            crlf += '\r';
        }
        crlf += char(b);
    }
    for (const auto& text : {std::string(reinterpret_cast<const char*>(m->data()), m->size()), crlf}) {
        const span<const byte> t(reinterpret_cast<const byte*>(text.data()), text.size());
        auto back = pgp::decrypt(t, keys);
        check(back && back->data.size() == size && (size == 0 || std::memcmp(back->data.as_span().data(), data, size) == 0), "an armored message does not read back");
        io::buffer in(t), out;
        check(pgp::decrypt_stream(in, out, keys).has_value(), "an armored stream does not read back");
        check(out.data().size() == size && (size == 0 || std::memcmp(out.data().data(), data, size) == 0), "an armored stream reads to other data");
    }
    return 0;
}
