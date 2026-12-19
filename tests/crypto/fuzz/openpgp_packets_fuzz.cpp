//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::openpgp (sgcl/crypto/openpgp.h) on any bytes, under a key made for
// each input. What must hold:
//
// - the bytes as a keyring: what reads writes back (to_bytes) to bytes that
//   read to the same certificates, and write the same bytes again;
// - the bytes as a message: none decrypts (to the fresh key, or with a
//   password: the Argon2 limit lowered to 1 MiB and 2 passes, so that the
//   fuzzer's time goes to the parser), whole or as a stream; as a signed
//   message or a signature, none verifies;
// - the bytes as data: encrypted to the key they decrypt back, whole and as
//   a stream; signed, the signature verifies, and not over other data;
// - the bytes as a message's plaintext, its packets as they are, encrypted
//   to the key (detail::encrypt_packets): when it opens whole and as a
//   stream, both give the same data (compressed layers decoded in one go,
//   and as they arrive through the decoders' windows; the seeds compressed_*
//   hold ZIP, ZLIB, BZip2 and stored layers in every packet form);
// - the bytes as a message to a fixed v4 RSA key (GnuPG's, below; the seeds
//   rsa_message and rsa_zlib_message are GnuPG's to it): when it opens
//   whole and as a stream, both give the same data (RSA's PKESK through its
//   implicit rejection).
//
// A difference aborts.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/openpgp_packets_fuzz.cpp 60
#include <sgcl/compress.h>
#include <sgcl/crypto/openpgp.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/fuzz/memory.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;
    namespace pgp = sgcl::crypto::openpgp;

    // GnuPG 2.5's v4 key, RSA 2048 with an RSA 2048 encryption subkey,
    // unprotected: a test key that guards nothing
    const char rsa_key_text[] = R"(-----BEGIN PGP PRIVATE KEY BLOCK-----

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
=/OAu
-----END PGP PRIVATE KEY BLOCK-----
)";

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "openpgp_packets_fuzz: %s\n", what);
            std::abort();
        }
    }

    bool same(const vector<byte>& a, const vector<byte>& b) {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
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
    // a keyring
    if (auto all = pgp::certificate::parse_all(d)) {
        for (const auto& c : *all) {
            auto b = c.to_bytes();
            auto again = pgp::certificate::parse(b);
            check(again.has_value(), "a certificate written does not read back");
            check(again->fingerprint() == c.fingerprint(), "a certificate read back is another");
            check(same(again->to_bytes(), b), "a certificate does not write the same bytes twice");
        }
    }
    pgp::key_options o;
    o.user_ids.push_back(string("Fuzz <f@example.org>"));
    auto key = pgp::secret_key::generate(o);
    vector<pgp::secret_key> keys;
    keys.push_back(key.clone());
    vector<pgp::certificate> certs;
    certs.push_back(key.public_certificate());
    // a message from outside: nothing opens
    check(!pgp::decrypt(d, keys), "a message decrypted to a key made for this input");
    pgp::limits l;
    l.max_argon2_memory = 1u << 20;
    l.max_argon2_passes = 2;
    check(!pgp::decrypt_with_password(d, span<const byte>(reinterpret_cast<const byte*>("pw"), 2), {}, l), "a message decrypted with a password no one used");
    {
        io::buffer in(d), out;
        check(!pgp::decrypt_stream(in, out, keys), "a stream decrypted to a key made for this input");
    }
    for (const auto& v : signed_message(d, certs)) {
        check(!v.valid, "a message verified that the key did not sign");
    }
    for (const auto& v : pgp::verify(span<const byte>(reinterpret_cast<const byte*>("x"), 1), d, certs)) {
        check(!v.valid, "a signature verified that the key did not make");
    }
    // the bytes as data: round trips
    pgp::encrypt_options eo;
    eo.armor = (size & 1) != 0;
    auto m = pgp::encrypt(d, certs, key, eo);
    check(m.has_value(), "data does not encrypt");
    auto back = pgp::decrypt(*m, keys, certs);
    check(back && back->data.size() == size && (size == 0 || std::memcmp(back->data.as_span().data(), data, size) == 0), "data does not decrypt back");
    check(back->signatures.size() == 1 && back->signatures[0].valid, "the signature inside does not verify");
    {
        io::buffer in(d), out;
        check(pgp::encrypt_stream(in, out, certs, eo).has_value(), "data does not encrypt as a stream");
        io::buffer again(out.data()), plain;
        check(pgp::decrypt_stream(again, plain, keys).has_value(), "a stream does not decrypt back");
        check(plain.data().size() == size && (size == 0 || std::memcmp(plain.data().data(), data, size) == 0), "a stream decrypts to other data");
    }
    // as a plaintext's packets: whole and as a stream alike
    {
        auto pm = pgp::detail::encrypt_packets(data, size, certs);
        check(pm.has_value(), "packets do not encrypt");
        auto whole = pgp::decrypt(*pm, keys);
        io::buffer in(span<const byte>(pm->data(), pm->size())), out;
        auto streamed = pgp::decrypt_stream(in, out, keys);
        if (whole && streamed) {
            check(whole->data.size() == out.data().size() &&
                      (out.data().size() == 0 || std::memcmp(whole->data.as_span().data(), out.data().data(), out.data().size()) == 0),
                  "packets decrypt whole and as a stream to other data");
        }
    }
    // to the fixed RSA key (a PKESK first): whole and as a stream alike
    if (size != 0 && (data[0] == 0xc1 || (data[0] & 0xfc) == 0x84)) {
        auto rk = pgp::secret_key::parse(span<const byte>(reinterpret_cast<const byte*>(rsa_key_text), sizeof rsa_key_text - 1));
        check(rk.has_value(), "the RSA key does not read");
        vector<pgp::secret_key> rks;
        rks.push_back(std::move(*rk));
        auto whole = pgp::decrypt(d, rks);
        io::buffer in(d), out;
        auto streamed = pgp::decrypt_stream(in, out, rks);
        if (whole && streamed) {
            check(whole->data.size() == out.data().size() &&
                      (out.data().size() == 0 || std::memcmp(whole->data.as_span().data(), out.data().data(), out.data().size()) == 0),
                  "a message to the RSA key decrypts whole and as a stream to other data");
        }
    }
    auto sig = pgp::sign(d, key);
    auto v = pgp::verify(d, sig, certs);
    check(v.size() == 1 && v[0].valid, "a signature does not verify");
    auto other = pgp::verify(span<const byte>(reinterpret_cast<const byte*>("other"), 5), sig, certs);
    check(other.size() == 1 && !other[0].valid, "a signature verifies over other data");
    return 0;
}
