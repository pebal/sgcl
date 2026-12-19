//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AES-CMAC, AES-CCM, AES-GCM-SIV and AES-XTS on any bytes, against OpenSSL 3.
// The first byte picks the mode and its sizes (the key's, CCM's nonce of 7 to
// 13 bytes and its tag of 4 to 16), the next two a bit to flip; then 64
// bytes of key, 13 of nonce, up to 40 of additional data, and the rest is
// the data. What must hold:
//
// - CMAC: the tag of the data fed in pieces of the input's sizes is
//   OpenSSL's, and verify takes it and refuses it with a bit flipped;
// - CCM and GCM-SIV: the data sealed is OpenSSL's ciphertext and tag, opens
//   back, in place too; with one bit flipped it does not open, and the
//   bytes open_to would have written are zero; the data itself as sealed
//   bytes does not open;
// - XTS (a unit of 16 bytes or more, the halves of the key made unequal):
//   the unit encrypted is OpenSSL's, decrypts back, in place too.
//
//   SGCL_FUZZ_LIBS="-I/opt/homebrew/opt/openssl@3/include /opt/homebrew/opt/openssl@3/lib/libcrypto.dylib" \
//       sh tests/fuzz/run.sh tests/crypto/fuzz/aes_modes_fuzz.cpp 300
#include <sgcl/crypto/crypto.h>

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/params.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;
    using bytes = std::vector<std::byte>;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "aes_modes_fuzz: %s\n", what);
            std::abort();
        }
    }

    unsigned char* u(bytes& b) {
        static unsigned char none = 0;
        return b.empty() ? &none : reinterpret_cast<unsigned char*>(b.data());
    }

    const unsigned char* u(const bytes& b) {
        static const unsigned char none = 0;
        return b.empty() ? &none : reinterpret_cast<const unsigned char*>(b.data());
    }

    bool all_zero(const std::byte* p, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (p[i] != std::byte(0)) {
                return false;
            }
        }
        return true;
    }

    void cmac(const bytes& key, const bytes& data, size_t piece) {
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, "CMAC", nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        const char* cipher = key.size() == 16 ? "AES-128-CBC" : key.size() == 24 ? "AES-192-CBC" : "AES-256-CBC";
        OSSL_PARAM params[] = {OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_CIPHER, const_cast<char*>(cipher), 0), OSSL_PARAM_construct_end()};
        EVP_MAC_init(ctx, u(key), key.size(), params);
        EVP_MAC_update(ctx, u(data), data.size());
        unsigned char want[16];
        size_t n = 0;
        EVP_MAC_final(ctx, want, &n, 16);
        EVP_MAC_CTX_free(ctx);
        EVP_MAC_free(mac);
        crypto::aes_cmac m(key);
        for (size_t at = 0; at < data.size(); at += piece) {
            m.update(span<const byte>(data.data() + at, std::min(piece, data.size() - at)));
        }
        auto tag = m.value();
        check(std::memcmp(tag.data(), want, 16) == 0, "cmac differs from OpenSSL");
        check(m.verify(tag), "cmac verify");
        tag[piece % 16] ^= std::byte(1);
        check(!m.verify(tag), "cmac verify of a wrong tag");
    }

    bytes ossl_ccm(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad, size_t tag) {
        const EVP_CIPHER* c = key.size() == 16 ? EVP_aes_128_ccm() : key.size() == 24 ? EVP_aes_192_ccm() : EVP_aes_256_ccm();
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, c, nullptr, nullptr, nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, int(nonce.size()), nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), nullptr);
        EVP_EncryptInit_ex(ctx, nullptr, nullptr, u(key), u(nonce));
        int len = 0;
        EVP_EncryptUpdate(ctx, nullptr, &len, nullptr, int(pt.size()));
        if (!aad.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u(aad), int(aad.size()));
        }
        bytes out(pt.size() + tag);
        EVP_EncryptUpdate(ctx, u(out), &len, u(pt), int(pt.size()));
        EVP_EncryptFinal_ex(ctx, u(out) + pt.size(), &len);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, int(tag), u(out) + pt.size());
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    bytes ossl_gcm_siv(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad) {
        static EVP_CIPHER* c128 = EVP_CIPHER_fetch(nullptr, "AES-128-GCM-SIV", nullptr);
        static EVP_CIPHER* c256 = EVP_CIPHER_fetch(nullptr, "AES-256-GCM-SIV", nullptr);
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, key.size() == 16 ? c128 : c256, nullptr, u(key), u(nonce));
        int len = 0;
        if (!aad.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u(aad), int(aad.size()));
        }
        bytes out(pt.size() + 16);
        EVP_EncryptUpdate(ctx, u(out), &len, u(pt), int(pt.size()));
        unsigned char none = 0;
        EVP_EncryptFinal_ex(ctx, &none, &len);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, u(out) + pt.size());
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    // seal against the oracle, open back, in place, a flipped bit, the data as a forgery
    template<class Aead>
    void aead(const Aead& a, size_t tag, const bytes& nonce, const bytes& aad, const bytes& data, const bytes& want, size_t flip) {
        auto sealed = a.seal(nonce, data, aad);
        check(sealed.size() == want.size() && std::memcmp(sealed.data(), want.data(), want.size()) == 0, "seal differs from OpenSSL");
        auto back = a.open(nonce, sealed, aad);
        check(back.has_value() && back->size() == data.size() && (data.empty() || std::memcmp(back->data(), data.data(), data.size()) == 0), "open");
        bytes buffer = data;
        buffer.resize(data.size() + tag);
        a.seal_to(buffer, nonce, span<const byte>(buffer.data(), data.size()), aad);
        check(std::memcmp(buffer.data(), want.data(), want.size()) == 0, "seal in place");
        auto m = a.open_to(buffer, nonce, buffer, aad);
        check(m.has_value() && *m == data.size(), "open in place");
        bytes damaged(sealed.begin(), sealed.end());
        const size_t bit = flip % (damaged.size() * 8);
        damaged[bit / 8] ^= std::byte(1u << (bit % 8));
        bytes out(data.size() + 1, std::byte(0x5a));
        auto r = a.open_to(out, nonce, damaged, aad);
        check(!r.has_value(), "a flipped bit opened");
        check(all_zero(out.data(), data.size()) && out[data.size()] == std::byte(0x5a), "a failed open left bytes");
        if (data.size() >= tag) {
            check(!a.open(nonce, data, aad).has_value(), "the data opened as sealed bytes");
        }
    }

    void xts(bytes key, const bytes& tweak, const bytes& data) {
        key[key.size() / 2] ^= std::byte(0x80);   // halves unequal (only equal ones are refused)
        if (std::memcmp(key.data(), key.data() + key.size() / 2, key.size() / 2) == 0) {
            key[0] ^= std::byte(1);
        }
        crypto::aes_xts x(key);
        array<std::byte, 16> t;
        std::memcpy(t.data(), tweak.data(), 16);
        bytes out(data.size()), want(data.size());
        x.encrypt_to(out, data, t);
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, key.size() == 32 ? EVP_aes_128_xts() : EVP_aes_256_xts(), nullptr, u(key), u(tweak));
        int len = 0;
        EVP_EncryptUpdate(ctx, u(want), &len, u(data), int(data.size()));
        EVP_CIPHER_CTX_free(ctx);
        check(out == want, "xts differs from OpenSSL");
        bytes back(data.size());
        x.decrypt_to(back, out, t);
        check(back == data, "xts decrypt");
        x.decrypt_to(out, out, t);
        check(out == data, "xts decrypt in place");
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    if (size < 3 + 64 + 16) {
        return 0;
    }
    const unsigned sel = p[0];
    const size_t flip = size_t(p[1]) << 8 | p[2];
    const std::byte* q = reinterpret_cast<const std::byte*>(p) + 3;
    size_t left = size - 3;
    bytes key_bytes(q, q + 64), nonce_bytes(q + 64, q + 80);
    q += 80;
    left -= 80;
    const size_t a = std::min<size_t>(sel >> 4, left);
    bytes aad(q, q + a);
    bytes data(q + a, q + left);
    const size_t key_sizes[3] = {16, 24, 32};
    switch (sel & 3) {
        case 0: {
            bytes key(key_bytes.begin(), key_bytes.begin() + key_sizes[(sel >> 2) % 3]);
            cmac(key, data, 1 + flip % 40);
            break;
        }
        case 1: {
            bytes key(key_bytes.begin(), key_bytes.begin() + key_sizes[(sel >> 2) % 3]);
            const size_t nonce_size = 7 + flip % 7;
            const size_t tag = 4 + 2 * ((flip >> 3) % 7);
            bytes nonce(nonce_bytes.begin(), nonce_bytes.begin() + nonce_size);
            if (data.size() > crypto::aes_ccm::max_plaintext_size(nonce_size)) {
                data.resize(size_t(crypto::aes_ccm::max_plaintext_size(nonce_size)));
            }
            crypto::aes_ccm c(key, tag);
            aead(c, tag, nonce, aad, data, ossl_ccm(key, nonce, data, aad, tag), flip);
            break;
        }
        case 2: {
            bytes key(key_bytes.begin(), key_bytes.begin() + ((sel >> 2) & 1 ? 32 : 16));
            bytes nonce(nonce_bytes.begin(), nonce_bytes.begin() + 12);
            crypto::aes_gcm_siv s(key);
            aead(s, 16, nonce, aad, data, ossl_gcm_siv(key, nonce, data, aad), flip);
            break;
        }
        default: {
            if (data.size() < 16) {
                return 0;
            }
            bytes key(key_bytes.begin(), key_bytes.begin() + ((sel >> 2) & 1 ? 64 : 32));
            xts(key, nonce_bytes, data);
            break;
        }
    }
    return 0;
}
