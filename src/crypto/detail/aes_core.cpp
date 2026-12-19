//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/aes_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
#if (defined(SGCL_CRYPTO_ARM64))
    SGCL_TARGET_ARM64_CRYPTO void aes_expand_arm64(AesArm64Key& k, const unsigned char* key, size_t key_size) noexcept {
        static constexpr uint8_t rcon[10] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};
        const uint8x16_t zero = vdupq_n_u8(0);
        const uint8x16_t rot = {13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15, 12};
        const uint8x16_t last = {12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15, 12, 13, 14, 15};
        if (key_size == 16) {
            uint8x16_t a = vld1q_u8(key);
            k.rk[0] = a;
            for (int r = 0; r < 10; ++r) {
                const uint8x16_t t = veorq_u8(vaeseq_u8(vqtbl1q_u8(a, rot), zero), vreinterpretq_u8_u32(vdupq_n_u32(rcon[r])));
                a = veorq_u8(aes_schedule_xor_prefix(a), t);
                k.rk[r + 1] = a;
            }
            k.rounds = 10;
            return;
        }
        uint8x16_t a = vld1q_u8(key), b = vld1q_u8(key + 16);
        k.rk[0] = a;
        k.rk[1] = b;
        for (int r = 0; r < 7; ++r) {
            const uint8x16_t t = veorq_u8(vaeseq_u8(vqtbl1q_u8(b, rot), zero), vreinterpretq_u8_u32(vdupq_n_u32(rcon[r])));
            a = veorq_u8(aes_schedule_xor_prefix(a), t);
            k.rk[2 * r + 2] = a;
            if (r == 6) {
                break;
            }
            const uint8x16_t u = vaeseq_u8(vqtbl1q_u8(a, last), zero);   // SubWord alone, the middle of the group
            b = veorq_u8(aes_schedule_xor_prefix(b), u);
            k.rk[2 * r + 3] = b;
        }
        k.rounds = 14;
    }

    SGCL_TARGET_ARM64_CRYPTO void aes_setup_arm64(AesArm64Key& k, const unsigned char* key, size_t key_size) noexcept {
        if (key_size != 24) {
            aes_expand_arm64(k, key, key_size);
        } else {
            unsigned char round_keys[240];
            k.rounds = aes_expand_key(key, key_size, round_keys, sub_word_arm64);
            for (unsigned r = 0; r <= k.rounds; ++r) {
                k.rk[r] = vld1q_u8(round_keys + 16 * r);
            }
            secure_zero(round_keys, sizeof round_keys);
        }
        for (unsigned r = k.rounds + 1; r < 15; ++r) {
            k.rk[r] = vdupq_n_u8(0);
        }
    }

    SGCL_TARGET_ARM64_CRYPTO void aes_setup_decrypt_arm64(AesArm64DecryptKey& d, const AesArm64Key& k) noexcept {
        const unsigned n = k.rounds;
        d.rk[0] = k.rk[n];
        for (unsigned i = 1; i < n; ++i) {
            d.rk[i] = vaesimcq_u8(k.rk[n - i]);
        }
        d.rk[n] = k.rk[0];
        for (unsigned r = n + 1; r < 15; ++r) {
            d.rk[r] = vdupq_n_u8(0);
        }
    }

    SGCL_TARGET_ARM64_CRYPTO uint8x16_t aes_decrypt_v(const AesArm64DecryptKey& d, unsigned rounds, uint8x16_t s) noexcept {
        for (unsigned r = 0; r + 1 < rounds; ++r) {
            s = vaesimcq_u8(vaesdq_u8(s, d.rk[r]));
        }
        return veorq_u8(vaesdq_u8(s, d.rk[rounds - 1]), d.rk[rounds]);
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_AES void aes_setup_x86(AesX86Key& k, const unsigned char* key, size_t key_size) noexcept {
        unsigned char round_keys[240];
        k.rounds = aes_expand_key(key, key_size, round_keys, sub_word_x86);
        for (unsigned r = 0; r <= k.rounds; ++r) {
            k.rk[r] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(round_keys + 16 * r));
        }
        for (unsigned r = k.rounds + 1; r < 15; ++r) {
            k.rk[r] = _mm_setzero_si128();
        }
        secure_zero(round_keys, sizeof round_keys);
    }

    SGCL_TARGET_X86_AES void aes_setup_decrypt_x86(AesX86DecryptKey& d, const AesX86Key& k) noexcept {
        const unsigned n = k.rounds;
        d.rk[0] = k.rk[n];
        for (unsigned i = 1; i < n; ++i) {
            d.rk[i] = _mm_aesimc_si128(k.rk[n - i]);
        }
        d.rk[n] = k.rk[0];
        for (unsigned r = n + 1; r < 15; ++r) {
            d.rk[r] = _mm_setzero_si128();
        }
    }

    SGCL_TARGET_X86_AES __m128i aes_decrypt_x(const __m128i* rk, unsigned rounds, __m128i s) noexcept {
        s = _mm_xor_si128(s, rk[0]);
        for (unsigned r = 1; r < rounds; ++r) {
            s = _mm_aesdec_si128(s, rk[r]);
        }
        return _mm_aesdeclast_si128(s, rk[rounds]);
    }
#endif

    void aes_setup_portable(AesPortableKey& k, const unsigned char* key, size_t key_size) noexcept {
        unsigned char round_keys[240];
        unsigned rounds = aes_expand_key(key, key_size, round_keys, sub_word_portable);
        aes_portable_load_round_keys(k, round_keys, rounds);
        for (unsigned r = rounds + 1; r < 15; ++r) {
            k.rk[r] = {};
        }
        secure_zero(round_keys, sizeof round_keys);
    }

    void aes_cbc_decrypt_portable(const AesPortableKey& k, unsigned char* iv, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        unsigned char c[64], b[64] = {};
        while (n > 0) {
            size_t m = n < 4 ? n : 4;
            sgcl::detail::copy_bytes(c, in, 16 * m);
            sgcl::detail::copy_bytes(b, in, 16 * m);
            aes_portable_decrypt4(k, b, b);
            for (size_t i = 0; i < 16 * m; ++i) {
                out[i] = (unsigned char)(b[i] ^ (i < 16 ? iv[i] : c[i - 16]));
            }
            std::memcpy(iv, c + 16 * (m - 1), 16);
            in += 16 * m;
            out += 16 * m;
            n -= m;
        }
        secure_zero(b, sizeof b);
    }

    void aes_setup(AesEncryptKey& k, const unsigned char* key, size_t key_size) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (sgcl::detail::cpu::crypto()) {
            k.path = AesPath::arm64;
            k.arm64 = AesArm64Key{};
            aes_setup_arm64(k.arm64, key, key_size);
            k.rounds = k.arm64.rounds;
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (sgcl::detail::cpu::aes()) {
            k.path = AesPath::x86;
            k.x86 = AesX86Key{};
            aes_setup_x86(k.x86, key, key_size);
            k.rounds = k.x86.rounds;
            return;
        }
#endif
        k.path = AesPath::portable;
        k.portable = AesPortableKey{};
        aes_setup_portable(k.portable, key, key_size);
        k.rounds = k.portable.rounds;
    }
}
