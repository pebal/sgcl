//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The AEADs' open on any bytes, and seal and open on any plaintext. The first
// byte picks the cipher (AES-128/192/256-GCM, ChaCha20-Poly1305,
// XChaCha20-Poly1305) and the length of the additional data; the key and the
// nonce come from the next bytes, the rest is the data. What must hold:
//
// - the data as sealed bytes does not open (a forgery would need the tag of
//   a key the input does not know; a chance of 2^-128), and the bytes open_to
//   would have written are zero after it, through a buffer and in place;
// - the data as plaintext seals and opens back to itself, in place too;
// - the sealed data with one bit changed (the bit chosen by the input) does
//   not open;
// - open_random of xchacha20_poly1305 on the data fails;
// - the processor's path is the portable one's: AES-GCM sealed by the key's
//   path (AESE/PMULL, AES-NI/PCLMULQDQ) and by the bitsliced one alike,
//   ChaCha20's keystream by the vector groups and block by block alike;
//   ChaCha20-Poly1305 sealed by the processor's paths (NEON's batches, its
//   seal with Poly1305 between ChaCha20's rounds, the vector Poly1305) as by
//   the portable parts (a ChaCha20 block and Poly1305 a block at a time,
//   RFC 8439 §2.8 put together here) and as by OpenSSL's
//   EVP_chacha20_poly1305; Poly1305 over the data's whole blocks by the
//   vector path and a block at a time alike.
//
// How many inputs of the ChaCha20-Poly1305 branch reached the deep paths is
// counted over the process and reported at its exit: data of 16 blocks or
// more (the vector Poly1305 takes a call from 16 blocks) and data of 1024
// bytes or more (the seal in one pass, from 1 KiB). A run of 1 000 inputs or
// more of that branch with none of either fails at its exit. The seeds
// beside the harness reach both: chachapoly-* within the default -max_len,
// large-chachapoly-* (64 KiB and 1 MiB of data, tests/fuzz/large_seeds.py)
// under SGCL_FUZZ_MAX_LEN=1048576.
//
// Built with the driver of tests/fuzz/driver.cpp under ASan and UBSan
// (its header has the command), or with -fsanitize=fuzzer where libFuzzer is.
#include <sgcl/crypto/crypto.h>
#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/gcm_core.h>
#include <sgcl/crypto/detail/poly1305.h>
#include <tests/fuzz/memory.h>

#include <openssl/evp.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;
    using bytes = std::vector<std::byte>;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    bool all_zero(const std::byte* p, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (p[i] != std::byte(0)) {
                return false;
            }
        }
        return true;
    }

    template<class Aead>
    void run(const bytes& key, const bytes& nonce, const bytes& aad, const bytes& data, size_t flip) {
        Aead a(key);
        // the data as a sealed message
        auto opened = a.open(nonce, data, aad);
        check(!opened.has_value());
        if (data.size() >= Aead::tag_size) {
            const size_t n = data.size() - Aead::tag_size;
            bytes out(n + 3, std::byte(0x5a));
            auto r = a.open_to(out, nonce, data, aad);
            check(!r.has_value() && r.error().code() == crypto::errc::authentication);
            check(all_zero(out.data(), n));
            check(out[n] == std::byte(0x5a));
            bytes in_place = data;
            check(!a.open_to(in_place, nonce, in_place, aad).has_value());
            check(all_zero(in_place.data(), n));
        }
        // the data as a plaintext
        auto sealed = a.seal(nonce, data, aad);
        check(sealed.size() == data.size() + Aead::tag_size);
        auto back = a.open(nonce, sealed, aad);
        check(back.has_value() && back->size() == data.size() && (data.empty() || std::memcmp(back->as_slice().data(), data.data(), data.size()) == 0));
        bytes buffer = data;
        buffer.resize(data.size() + Aead::tag_size);
        check(a.seal_to(buffer, nonce, span<const byte>(buffer.data(), data.size()), aad) == buffer.size());
        check(std::memcmp(buffer.data(), sealed.data(), sealed.size()) == 0);
        auto m = a.open_to(buffer, nonce, buffer, aad);
        check(m.has_value() && *m == data.size() && (data.empty() || std::memcmp(buffer.data(), data.data(), data.size()) == 0));
        // one bit changed
        bytes damaged(sealed.begin(), sealed.end());
        const size_t bit = flip % (damaged.size() * 8);
        damaged[bit / 8] ^= std::byte(1u << (bit % 8));
        check(!a.open(nonce, damaged, aad).has_value());
    }
}

namespace {
    namespace d = sgcl::crypto::detail;

    const unsigned char* u(const bytes& b) {
        return reinterpret_cast<const unsigned char*>(b.data());
    }

    void gcm_paths(const bytes& key, const bytes& nonce, const bytes& aad, const bytes& data) {
        d::GcmKey fast;
        d::gcm_setup(fast, u(key), key.size());
        d::GcmKey plain;
        plain.aes.path = d::AesPath::portable;
        plain.aes.portable = d::AesPortableKey{};
        d::aes_setup_portable(plain.aes.portable, u(key), key.size());
        plain.aes.rounds = plain.aes.portable.rounds;
        unsigned char h[16] = {};
        d::aes_encrypt_block(plain.aes, h, h);
        d::ghash_init(plain.ghash, h, d::AesPath::portable);
        std::vector<unsigned char> a(data.size() + 16), b(data.size() + 16);
        d::gcm_seal(fast, u(nonce), u(data), data.size(), u(aad), aad.size(), a.data());
        d::gcm_seal(plain, u(nonce), u(data), data.size(), u(aad), aad.size(), b.data());
        check(a == b);
    }

    void chacha_paths(const bytes& key, const bytes& nonce, const bytes& data, uint32_t counter) {
        d::ChachaState s;
        d::chacha_load(s, u(key), u(nonce));
        std::vector<unsigned char> fast(data.size()), plain(data.size());
        d::chacha_xor(s, counter, u(data), fast.data(), data.size());
        unsigned char block[64];
        for (size_t at = 0; at < data.size(); at += 64) {
            d::chacha_block(s, counter + uint32_t(at / 64), block);
            for (size_t i = at; i < data.size() && i < at + 64; ++i) {
                plain[i] = (unsigned char)(u(data)[i] ^ block[i - at]);
            }
        }
        check(fast == plain);
    }

    // RFC 8439 §2.8 from the portable parts: block 0's first 32 bytes the
    // one-time key, the text XORed with the blocks from 1, Poly1305 a block
    // at a time over the padded aad, the padded ciphertext and the lengths
    std::vector<unsigned char> chachapoly_portable(const bytes& key, const bytes& nonce, const bytes& aad, const bytes& data) {
        d::ChachaState s;
        d::chacha_load(s, u(key), u(nonce));
        unsigned char block[64];
        d::chacha_block(s, 0, block);
        d::Poly1305 mac;
        mac.init(block);
        std::vector<unsigned char> out(data.size() + 16);
        for (size_t at = 0; at < data.size(); at += 64) {
            d::chacha_block(s, uint32_t(1 + at / 64), block);
            for (size_t i = at; i < data.size() && i < at + 64; ++i) {
                out[i] = (unsigned char)(u(data)[i] ^ block[i - at]);
            }
        }
        const auto padded = [&](const unsigned char* p, size_t n) {
            for (size_t at = 0; at < n; at += 16) {
                unsigned char b[16] = {};
                std::memcpy(b, p + at, n - at < 16 ? n - at : 16);
                mac.blocks_scalar(b, 1, d::Poly1305::whole);
            }
        };
        padded(u(aad), aad.size());
        padded(out.data(), data.size());
        unsigned char lengths[16];
        d::store_le64(lengths, aad.size());
        d::store_le64(lengths + 8, data.size());
        mac.blocks_scalar(lengths, 1, d::Poly1305::whole);
        mac.finish(out.data() + data.size());
        return out;
    }

    std::vector<unsigned char> chachapoly_openssl(const bytes& key, const bytes& nonce, const bytes& aad, const bytes& data) {
        std::vector<unsigned char> out(data.size() + 16);
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        int len = 0;
        EVP_EncryptInit_ex(ctx, EVP_chacha20_poly1305(), nullptr, u(key), u(nonce));
        if (!aad.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u(aad), int(aad.size()));
        }
        if (!data.empty()) {
            EVP_EncryptUpdate(ctx, out.data(), &len, u(data), int(data.size()));
        }
        EVP_EncryptFinal_ex(ctx, out.data() + data.size(), &len);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, out.data() + data.size());
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    void chachapoly_paths(const bytes& key, const bytes& nonce, const bytes& aad, const bytes& data) {
        crypto::chacha20_poly1305 a(key);
        std::vector<unsigned char> sealed(data.size() + 16);
        a.seal_to(span<byte>(reinterpret_cast<std::byte*>(sealed.data()), sealed.size()), nonce, data, aad);
        {
            sgcl_fuzz::unmetered off;   // the references and their buffers
            check(sealed == chachapoly_portable(key, nonce, aad, data));
            check(sealed == chachapoly_openssl(key, nonce, aad, data));
        }
        d::Poly1305 fast, plain;
        fast.init(u(key));
        plain.init(u(key));
        fast.blocks(u(data), data.size() / 16, d::Poly1305::whole);
        plain.blocks_scalar(u(data), data.size() / 16, d::Poly1305::whole);
        unsigned char x[16], y[16];
        fast.finish(x);
        plain.finish(y);
        check(std::memcmp(x, y, 16) == 0);
    }
}

namespace {
    struct Reach {
        size_t inputs = 0;       // of the ChaCha20-Poly1305 branch
        size_t vector_mac = 0;   // data of 16 blocks or more
        size_t one_pass = 0;     // data of 1024 bytes or more
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "aead_fuzz: chacha20_poly1305 inputs %zu, the vector Poly1305 (16 blocks or more) in %zu, the one-pass seal (1024 bytes or more) in %zu\n",
                     reach.inputs, reach.vector_mac, reach.one_pass);
        const bool lost = reach.inputs >= ReachInputs && (reach.vector_mac == 0 || reach.one_pass == 0);
        if (lost) {
            std::fprintf(stderr, "aead_fuzz: the vector Poly1305 or the one-pass seal was never reached: the run fails\n");
        }
        check(!lost);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    if (size < 1 + 32 + 24 + 2) {
        return 0;
    }
    const unsigned which = p[0] % 5;
    const size_t aad_size = p[0] / 5 % 40;
    const size_t flip = size_t(p[1]) << 8 | p[2];
    p += 3;
    size_t left = size - 3;
    bytes key(reinterpret_cast<const std::byte*>(p), reinterpret_cast<const std::byte*>(p) + 32);
    p += 32;
    left -= 32;
    bytes nonce(reinterpret_cast<const std::byte*>(p), reinterpret_cast<const std::byte*>(p) + 24);
    p += 24;
    left -= 24;
    const size_t a = aad_size < left ? aad_size : left;
    bytes aad(reinterpret_cast<const std::byte*>(p), reinterpret_cast<const std::byte*>(p) + a);
    p += a;
    left -= a;
    bytes data(reinterpret_cast<const std::byte*>(p), reinterpret_cast<const std::byte*>(p) + left);
    switch (which) {
        case 0: key.resize(16); nonce.resize(12); run<crypto::aes_gcm>(key, nonce, aad, data, flip); gcm_paths(key, nonce, aad, data); break;
        case 1: key.resize(24); nonce.resize(12); run<crypto::aes_gcm>(key, nonce, aad, data, flip); gcm_paths(key, nonce, aad, data); break;
        case 2: nonce.resize(12); run<crypto::aes_gcm>(key, nonce, aad, data, flip); gcm_paths(key, nonce, aad, data); break;
        case 3:
            nonce.resize(12);
            ++reach.inputs;
            reach.vector_mac += data.size() >= 16 * 16;
            reach.one_pass += data.size() >= 1024;
            run<crypto::chacha20_poly1305>(key, nonce, aad, data, flip);
            chacha_paths(key, nonce, data, uint32_t(flip));
            chachapoly_paths(key, nonce, aad, data);
            break;
        default: {
            run<crypto::xchacha20_poly1305>(key, nonce, aad, data, flip);
            crypto::xchacha20_poly1305 x(key);
            check(!x.open_random(data, aad).has_value());
            break;
        }
    }
    return 0;
}
