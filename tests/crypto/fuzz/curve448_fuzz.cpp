//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Ed448 and X448 (sgcl/crypto/ed448.h, x448.h) on any bytes, against
// OpenSSL's EVP_PKEY_ED448 and EVP_PKEY_X448. The first byte picks the
// context's length (0..255, capped by what is there); then a seed of 57
// bytes, a peer's u of 56, 114 bytes taken as a signature, the context,
// the rest the message. What must hold:
//
// - the seed's public key and its signatures (pure and Ed448ph, under the
//   context) are OpenSSL's, and verify; the same signature under one bit
//   more of context does not;
// - the 114 bytes as a signature verify here exactly when OpenSSL verifies
//   them (the strict decoding: a y of p or more, the unused bits, S >= L);
// - the first 57 bytes as a public key read here exactly when OpenSSL reads
//   them as a point, and a key read writes back to the same bytes;
// - X448 of the seed's first 56 bytes and the peer's u is OpenSSL's (the
//   all-zero result refused on both sides), and the shared secret of two
//   keys is the same both ways;
// - the DER of the keys reads back to the same keys.
//
// A difference aborts.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/curve448_fuzz.cpp 60
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/x448.h>
#include <tests/fuzz/memory.h>

#include <openssl/evp.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;
    namespace ed448 = sgcl::crypto::ed448;
    namespace x448 = sgcl::crypto::x448;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "curve448_fuzz: %s\n", what);
            std::abort();
        }
    }

    span<const byte> view(const uint8_t* p, size_t n) {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    bool ossl_verify(const uint8_t* pub, const uint8_t* msg, size_t n, const uint8_t* sig, const uint8_t* ctx, size_t cn, bool ph) {
        sgcl_fuzz::unmetered off;
        EVP_PKEY* k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED448, nullptr, pub, 57);
        if (!k) {
            return false;
        }
        OSSL_PARAM params[3];
        size_t i = 0;
        params[i++] = OSSL_PARAM_construct_utf8_string("instance", const_cast<char*>(ph ? "Ed448ph" : "Ed448"), 0);
        if (cn) {
            params[i++] = OSSL_PARAM_construct_octet_string("context-string", const_cast<uint8_t*>(ctx), cn);
        }
        params[i] = OSSL_PARAM_construct_end();
        EVP_MD_CTX* c = EVP_MD_CTX_new();
        static const uint8_t none = 0;
        bool ok = EVP_DigestVerifyInit_ex(c, nullptr, nullptr, nullptr, nullptr, k, params) == 1
               && EVP_DigestVerify(c, sig, 114, n ? msg : &none, n) == 1;
        EVP_MD_CTX_free(c);
        EVP_PKEY_free(k);
        return ok;
    }

    bool ossl_sign(const uint8_t* seed, const uint8_t* msg, size_t n, const uint8_t* ctx, size_t cn, bool ph, uint8_t* sig, uint8_t* pub) {
        sgcl_fuzz::unmetered off;
        EVP_PKEY* k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED448, nullptr, seed, 57);
        size_t pn = 57;
        EVP_PKEY_get_raw_public_key(k, pub, &pn);
        OSSL_PARAM params[3];
        size_t i = 0;
        params[i++] = OSSL_PARAM_construct_utf8_string("instance", const_cast<char*>(ph ? "Ed448ph" : "Ed448"), 0);
        if (cn) {
            params[i++] = OSSL_PARAM_construct_octet_string("context-string", const_cast<uint8_t*>(ctx), cn);
        }
        params[i] = OSSL_PARAM_construct_end();
        EVP_MD_CTX* c = EVP_MD_CTX_new();
        static const uint8_t none = 0;
        size_t sn = 114;
        bool ok = EVP_DigestSignInit_ex(c, nullptr, nullptr, nullptr, nullptr, k, params) == 1
               && EVP_DigestSign(c, sig, &sn, n ? msg : &none, n) == 1;
        EVP_MD_CTX_free(c);
        EVP_PKEY_free(k);
        return ok;
    }

    // X448 by OpenSSL; false when it refuses (the all-zero result)
    bool ossl_x448(const uint8_t* priv, const uint8_t* peer, uint8_t* out) {
        sgcl_fuzz::unmetered off;
        EVP_PKEY* a = EVP_PKEY_new_raw_private_key(EVP_PKEY_X448, nullptr, priv, 56);
        EVP_PKEY* b = EVP_PKEY_new_raw_public_key(EVP_PKEY_X448, nullptr, peer, 56);
        EVP_PKEY_CTX* c = EVP_PKEY_CTX_new(a, nullptr);
        size_t n = 56;
        bool ok = EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, b) == 1 && EVP_PKEY_derive(c, out, &n) == 1 && n == 56;
        EVP_PKEY_CTX_free(c);
        EVP_PKEY_free(a);
        EVP_PKEY_free(b);
        return ok;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 + 57 + 56 + 114) {
        return 0;
    }
    const uint8_t* seed = data + 1;
    const uint8_t* peer = seed + 57;
    const uint8_t* sig = peer + 56;
    const uint8_t* rest = sig + 114;
    size_t left = size - (1 + 57 + 56 + 114);
    const size_t cn = data[0] < left ? data[0] : left;
    const uint8_t* ctx = rest;
    const uint8_t* msg = rest + cn;
    const size_t n = left - cn;

    // signatures of the seed, both forms
    auto key = ed448::private_key::from_seed(view(seed, 57));
    check(key.has_value(), "a seed refused");
    const auto pub = key->public_key();
    for (bool ph : {false, true}) {
        uint8_t theirs[114], their_pub[57];
        check(ossl_sign(seed, msg, n, ctx, cn, ph, theirs, their_pub), "OpenSSL did not sign");
        check(std::memcmp(pub.bytes().data(), their_pub, 57) == 0, "the public key is not OpenSSL's");
        auto ours = ph ? key->sign_prehashed(view(msg, n), view(ctx, cn)) : key->sign(view(msg, n), view(ctx, cn));
        check(std::memcmp(ours.data(), theirs, 114) == 0, "the signature is not OpenSSL's");
        const bool v = ph ? pub.verify_prehashed(view(msg, n), ours, view(ctx, cn)) : pub.verify(view(msg, n), ours, view(ctx, cn));
        check(v, "our signature does not verify");
        if (cn < 255 && cn < left) {   // one byte more of context
            const bool w = ph ? pub.verify_prehashed(view(msg, n), ours, view(ctx, cn + 1)) : pub.verify(view(msg, n), ours, view(ctx, cn + 1));
            check(!w, "a signature verifies under another context");
        }
    }
    // the 114 bytes as a signature, the first 57 as a key: as OpenSSL decides
    check(pub.verify(view(msg, n), view(sig, 114), view(ctx, cn)) == ossl_verify(reinterpret_cast<const uint8_t*>(pub.bytes().data()), msg, n, sig, ctx, cn, false),
          "a signature's verdict is not OpenSSL's");
    auto k2 = ed448::public_key::from_bytes(view(sig, 57));
    {
        sgcl_fuzz::unmetered off;
        EVP_PKEY* o = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED448, nullptr, sig, 57);
        // OpenSSL takes any 57 bytes as a key and checks the point when it
        // verifies: a key we refuse verifies nothing there
        if (o && !k2) {
            check(!ossl_verify(sig, msg, n, sig, ctx, cn, false), "OpenSSL verified under a key we refuse");
        }
        EVP_PKEY_free(o);
    }
    if (k2) {
        check(std::memcmp(k2->bytes().data(), sig, 57) == 0, "a key read does not write back to its bytes");
        auto der = k2->to_pkix_der();
        auto back = ed448::public_key::from_pkix_der(der);
        check(back && *back == *k2, "a key's DER does not read back");
    }
    // X448
    auto xk = x448::private_key::from_bytes(view(seed, 56));
    auto xp = x448::public_key::from_bytes(view(peer, 56));
    check(xk && xp, "X448 refused 56 bytes");
    uint8_t want[56];
    const bool theirs = ossl_x448(seed, peer, want);
    auto s = xk->shared_secret(*xp);
    check(s.has_value() == theirs, "X448's refusal is not OpenSSL's");
    if (s) {
        check(std::memcmp(s->bytes().data(), want, 56) == 0, "X448 is not OpenSSL's");
    }
    auto other = x448::private_key::from_bytes(view(sig, 56));
    auto ab = xk->shared_secret(other->public_key()), ba = other->shared_secret(xk->public_key());
    check(ab && ba && std::memcmp(ab->bytes().data(), ba->bytes().data(), 56) == 0, "X448 is not the same both ways");
    auto der = xk->to_pkcs8_der();
    auto xback = x448::private_key::from_pkcs8_der(der.as_span());
    check(xback && *xback == *xk, "an X448 key's DER does not read back");
    return 0;
}
