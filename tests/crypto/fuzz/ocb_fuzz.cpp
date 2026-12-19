//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AES-OCB (sgcl/crypto/ocb.h) on any bytes, against OpenSSL's OCB. The first
// byte picks the key's length (16, 24, 32), the tag's (16, 12, 8) and the
// nonce's (1..15); the second the additional data's length (0..255, capped
// by what is there); then the key, the nonce, the additional data, the rest
// the data. What must hold:
//
// - the data as a plaintext seals to OpenSSL's bytes, and opens back to
//   itself, through a vector and in place;
// - the data as sealed bytes does not open (a forgery needs the key), and
//   the bytes open_to would have written are zero after it;
// - the sealed data with one bit changed (chosen by the input) does not
//   open, on our side and on OpenSSL's.
//
// A difference aborts.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/ocb_fuzz.cpp 60
#include <sgcl/crypto/ocb.h>
#include <tests/fuzz/memory.h>

#include <openssl/evp.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;
    using bytes = std::vector<std::byte>;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "ocb_fuzz: %s\n", what);
            std::abort();
        }
    }

    const unsigned char* u(const bytes& b) {
        return reinterpret_cast<const unsigned char*>(b.data());
    }

    unsigned char* u(bytes& b) {
        return reinterpret_cast<unsigned char*>(b.data());
    }

    const EVP_CIPHER* cipher(size_t key_size) {
        return key_size == 16 ? EVP_aes_128_ocb() : key_size == 24 ? EVP_aes_192_ocb() : EVP_aes_256_ocb();
    }

    // OpenSSL's seal (encrypt = true) or open of data; false when its open fails
    bool ossl(bool encrypt, const bytes& key, const bytes& nonce, const bytes& aad, const bytes& in, size_t tag, bytes& out) {
        sgcl_fuzz::unmetered off;
        const size_t n = encrypt ? in.size() : in.size() - tag;
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_CipherInit_ex(ctx, cipher(key.size()), nullptr, nullptr, nullptr, encrypt ? 1 : 0);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, int(nonce.size()), nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), nullptr);
        EVP_CipherInit_ex(ctx, nullptr, nullptr, u(key), u(nonce), encrypt ? 1 : 0);
        int len = 0;
        if (!aad.empty()) {
            EVP_CipherUpdate(ctx, nullptr, &len, u(aad), int(aad.size()));
        }
        out.assign(n + 16 + tag, std::byte(0));
        int k = 0;
        if (n > 0) {
            EVP_CipherUpdate(ctx, u(out), &k, u(in), int(n));
        }
        if (!encrypt) {
            bytes t(in.end() - ptrdiff_t(tag), in.end());
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), u(t));
        }
        int m = 0;
        const bool ok = EVP_CipherFinal_ex(ctx, u(out) + k, &m) > 0;
        if (encrypt) {
            EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, int(tag), u(out) + n);
            out.resize(n + tag);
        } else {
            out.resize(n);
        }
        EVP_CIPHER_CTX_free(ctx);
        return ok;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    const size_t key_size = 16 + 8 * (data[0] % 3);
    const size_t tag = data[0] / 3 % 3 == 0 ? 16 : data[0] / 3 % 3 == 1 ? 12 : 8;
    const size_t nonce_size = 1 + data[0] / 9 % 15;
    size_t at = 2;
    if (size < at + key_size + nonce_size) {
        return 0;
    }
    auto take = [&](size_t n) {
        bytes b(reinterpret_cast<const std::byte*>(data + at), reinterpret_cast<const std::byte*>(data + at + n));
        at += n;
        return b;
    };
    const bytes key = take(key_size);
    const bytes nonce = take(nonce_size);
    const bytes aad = take(std::min<size_t>(data[1], size - at));
    const bytes text = take(size - at);
    crypto::aes_ocb a(key, tag);

    // the data as a plaintext
    auto sealed = a.seal(nonce, text, aad);
    bytes theirs;
    ossl(true, key, nonce, aad, text, tag, theirs);
    check(sealed.size() == theirs.size() && std::memcmp(sealed.data(), theirs.data(), theirs.size()) == 0, "seal differs from OpenSSL's");
    auto back = a.open(nonce, theirs, aad);
    check(back.has_value() && back->size() == text.size() && (text.empty() || std::memcmp(back->as_slice().data(), text.data(), text.size()) == 0), "open of a seal is not the plaintext");
    bytes buffer = theirs;
    auto m = a.open_to(buffer, nonce, buffer, aad);
    check(m.has_value() && *m == text.size() && (text.empty() || std::memcmp(buffer.data(), text.data(), text.size()) == 0), "open in place is not the plaintext");

    // the data as sealed bytes
    if (text.size() >= tag) {
        bytes out(text.size() - tag, std::byte(0x5a));
        auto r = a.open_to(out, nonce, text, aad);
        check(!r.has_value(), "random bytes opened");
        for (auto b : out) {
            check(b == std::byte(0), "a failed open left bytes");
        }
    }

    // one bit changed
    bytes damaged = theirs;
    const size_t bit = (size_t(data[1]) * 131 + text.size()) % (damaged.size() * 8);
    damaged[bit / 8] ^= std::byte(1u << (bit % 8));
    check(!a.open(nonce, damaged, aad).has_value(), "a damaged message opened");
    bytes none;
    check(!ossl(false, key, nonce, aad, damaged, tag, none), "OpenSSL opened a damaged message");
    return 0;
}
