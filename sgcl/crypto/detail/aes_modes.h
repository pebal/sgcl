//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// The block loops of CMAC, CCM, XTS and GCM-SIV over the module's AES keys
// (aes_core.h), each on the key's path:
//
// - aes_cbc_mac: the CBC-MAC chain of CMAC and of CCM's authentication,
//   one block after another (each waits for the one before), the round
//   keys in registers for the call and the block XORed into the first
//   round key off the chain's path, as CBC's encryption (aes_cbc.h);
// - aes_ccm_blocks: CCM's whole blocks in one loop, eight counter blocks
//   through the rounds together and the eight plaintext blocks through the
//   chain, so that the out-of-order core runs the next batch's keystream
//   beside this batch's chain;
// - aes_xts_blocks: XTS's whole blocks, eight at a time, each block XORed
//   with its tweak before and after the cipher, the tweak multiplied by x
//   (alpha) in GF(2^128) from block to block — on the integer unit, whose
//   five operations a block stay off the vector pipes the rounds keep busy
//   (on the vector unit the doubling's ten operations a block cost XTS a
//   quarter of its speed, measured);
// - aes_ctr32le_blocks: GCM-SIV's counter mode, whose counter is the first
//   32 bits of the block read little-endian, modulo 2^32 (RFC 8452 §4).
//
// Nothing here branches on a key or on data: the loops' trip counts are
// the lengths, the tweak's doubling takes its carry through a mask.
namespace sgcl::inline v1::crypto::detail {
    // The tweak times x in GF(2^128) as IEEE 1619 §5.2 writes it: the block
    // a little-endian number, shifted left by one, 0x87 XORed into its low
    // byte when a bit falls off the top
    SGCL_INLINE_HOT void xts_double(uint64_t& lo, uint64_t& hi) noexcept {
        const uint64_t carry = hi >> 63;
        hi = hi << 1 | lo >> 63;
        lo = lo << 1 ^ (uint64_t(0x87) & (uint64_t(0) - carry));
    }

#if defined(SGCL_CRYPTO_ARM64)
    template<unsigned Rounds>
    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_cbc_mac_arm64_r(const AesArm64Key& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        // the chain carried without the last round key (aes_cbc.h)
        const uint8x16_t first = veorq_u8(rk[0], rk[Rounds]);
        uint8x16_t c = veorq_u8(vld1q_u8(chain), rk[Rounds]);
        for (; n > 0; --n) {
            uint8x16_t s = vaesmcq_u8(vaeseq_u8(c, veorq_u8(vld1q_u8(in), first)));
            for (unsigned r = 1; r + 1 < Rounds; ++r) {
                s = vaesmcq_u8(vaeseq_u8(s, rk[r]));
            }
            c = vaeseq_u8(s, rk[Rounds - 1]);
            in += 16;
        }
        vst1q_u8(chain, veorq_u8(c, rk[Rounds]));
        // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
    }

    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_cbc_mac_arm64(const AesArm64Key& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept {
        switch (k.rounds) {
            case 10: aes_cbc_mac_arm64_r<10>(k, chain, in, n); break;
            case 12: aes_cbc_mac_arm64_r<12>(k, chain, in, n); break;
            default: aes_cbc_mac_arm64_r<14>(k, chain, in, n); break;
        }
    }

    // n whole blocks of CCM: the keystream of the counter blocks from c
    // XORed into in to out (which may be in), the plaintext (in when
    // encrypting, out when decrypting) through the CBC-MAC chain
    template<unsigned Rounds, bool Encrypt>
    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_ccm_blocks_arm64_r(const AesArm64Key& k, Counter& ctr, unsigned char* chain, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        const uint8x16_t first = veorq_u8(rk[0], rk[Rounds]);
        uint8x16_t c = veorq_u8(vld1q_u8(chain), rk[Rounds]);
        auto mac = [&](uint8x16_t p) SGCL_INLINE_ARM64_CRYPTO {
            uint8x16_t s = vaesmcq_u8(vaeseq_u8(c, veorq_u8(p, first)));
            for (unsigned r = 1; r + 1 < Rounds; ++r) {
                s = vaesmcq_u8(vaeseq_u8(s, rk[r]));
            }
            c = vaeseq_u8(s, rk[Rounds - 1]);
        };
        while (n >= 8) {
            uint8x16_t b[8];
            counter_blocks8<false>(ctr, b);
            aes_encrypt8<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                const uint8x16_t x = vld1q_u8(in + 16 * i);
                const uint8x16_t y = veorq_u8(x, b[i]);
                vst1q_u8(out + 16 * i, y);
                mac(Encrypt ? x : y);
            }
            ctr = counter_add<false>(ctr, 8);
            in += 128;
            out += 128;
            n -= 8;
        }
        for (; n > 0; --n) {
            const uint8x16_t s = aes_encrypt_v(k, counter_vector(ctr));
            const uint8x16_t x = vld1q_u8(in);
            const uint8x16_t y = veorq_u8(x, s);
            vst1q_u8(out, y);
            mac(Encrypt ? x : y);
            ctr = counter_add<false>(ctr, 1);
            in += 16;
            out += 16;
        }
        vst1q_u8(chain, veorq_u8(c, rk[Rounds]));
        // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
    }

    template<bool Encrypt>
    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_ccm_blocks_arm64(const AesArm64Key& k, Counter& ctr, unsigned char* chain, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        switch (k.rounds) {
            case 10: aes_ccm_blocks_arm64_r<10, Encrypt>(k, ctr, chain, in, out, n); break;
            case 12: aes_ccm_blocks_arm64_r<12, Encrypt>(k, ctr, chain, in, out, n); break;
            default: aes_ccm_blocks_arm64_r<14, Encrypt>(k, ctr, chain, in, out, n); break;
        }
    }

    // The tweak times x on the vector unit: each half shifted left, the bit
    // that leaves the low half into the high one, the bit that leaves the
    // high half as 0x87 into the low one, through masks
    SGCL_INLINE_HOT uint64x2_t xts_double_v(uint64x2_t t) noexcept {
        const uint64x2_t poly = vcombine_u64(vcreate_u64(0x87), vcreate_u64(1));
        uint64x2_t carry = vshrq_n_u64(t, 63);
        carry = vextq_u64(carry, carry, 1);
        const uint64x2_t mask = vreinterpretq_u64_s64(vnegq_s64(vreinterpretq_s64_u64(carry)));
        return veorq_u64(vshlq_n_u64(t, 1), vandq_u64(mask, poly));
    }

    // n whole blocks of XTS from in to out (which may be in) under the
    // round keys rk (the encryption's, or the equivalent inverse cipher's),
    // tweak the first block's, left as the block after the last's
    template<unsigned Rounds, bool Encrypt>
    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_xts_blocks_arm64_r(const uint8x16_t* keys, unsigned char* tweak, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = keys[r];
        }
        // the tweaks of a group doubled one after another on the integer
        // unit, off the vector pipes the rounds keep busy, and moved in
        uint64_t lo = load_le64(tweak), hi = load_le64(tweak + 8);
        while (n >= 8) {
            uint8x16_t b[8], tw[8];
            for (int i = 0; i < 8; ++i) {
                tw[i] = vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(lo), vcreate_u64(hi)));
                xts_double(lo, hi);
                b[i] = veorq_u8(vld1q_u8(in + 16 * i), tw[i]);
            }
            if constexpr (Encrypt) {
                aes_encrypt8<Rounds>(rk, b);
            } else {
                aes_decrypt8<Rounds>(rk, b);
            }
            for (int i = 0; i < 8; ++i) {
                vst1q_u8(out + 16 * i, veorq_u8(b[i], tw[i]));
            }
            in += 128;
            out += 128;
            n -= 8;
        }
        uint64x2_t t = vcombine_u64(vcreate_u64(lo), vcreate_u64(hi));
        for (; n > 0; --n) {
            const uint8x16_t tw = vreinterpretq_u8_u64(t);
            uint8x16_t s = veorq_u8(vld1q_u8(in), tw);
            for (unsigned r = 0; r + 1 < Rounds; ++r) {
                s = Encrypt ? vaesmcq_u8(vaeseq_u8(s, rk[r])) : vaesimcq_u8(vaesdq_u8(s, rk[r]));
            }
            s = veorq_u8(Encrypt ? vaeseq_u8(s, rk[Rounds - 1]) : vaesdq_u8(s, rk[Rounds - 1]), rk[Rounds]);
            vst1q_u8(out, veorq_u8(s, tw));
            t = xts_double_v(t);
            in += 16;
            out += 16;
        }
        vst1q_u8(tweak, vreinterpretq_u8_u64(t));
        // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
    }

    template<bool Encrypt>
    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_xts_blocks_arm64(const uint8x16_t* keys, unsigned rounds, unsigned char* tweak, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        switch (rounds) {
            case 10: aes_xts_blocks_arm64_r<10, Encrypt>(keys, tweak, in, out, n); break;
            case 12: aes_xts_blocks_arm64_r<12, Encrypt>(keys, tweak, in, out, n); break;
            default: aes_xts_blocks_arm64_r<14, Encrypt>(keys, tweak, in, out, n); break;
        }
    }

    // GCM-SIV's counter: the first 32-bit word little-endian, the native
    // order of the lane, so a vector addition counts it
    template<unsigned Rounds>
    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_ctr32le_arm64_r(const AesArm64Key& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(counter));
        const uint32x4_t one = vsetq_lane_u32(1, vdupq_n_u32(0), 0);
        while (n >= 8) {
            uint8x16_t b[8];
            for (int i = 0; i < 8; ++i) {
                b[i] = vreinterpretq_u8_u32(v);
                v = vaddq_u32(v, one);
            }
            aes_encrypt8<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                vst1q_u8(out + 16 * i, veorq_u8(vld1q_u8(in + 16 * i), b[i]));
            }
            in += 128;
            out += 128;
            n -= 8;
        }
        for (; n > 0; --n) {
            const uint8x16_t s = aes_encrypt_v(k, vreinterpretq_u8_u32(v));
            vst1q_u8(out, veorq_u8(vld1q_u8(in), s));
            v = vaddq_u32(v, one);
            in += 16;
            out += 16;
        }
        vst1q_u8(counter, vreinterpretq_u8_u32(v));
        // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
    }

    SGCL_TARGET_ARM64_CRYPTO
    inline void aes_ctr32le_arm64(const AesArm64Key& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        switch (k.rounds) {
            case 10: aes_ctr32le_arm64_r<10>(k, counter, in, out, n); break;
            case 12: aes_ctr32le_arm64_r<12>(k, counter, in, out, n); break;
            default: aes_ctr32le_arm64_r<14>(k, counter, in, out, n); break;
        }
    }
#endif

#if defined(SGCL_CRYPTO_X86)
    template<unsigned Rounds>
    SGCL_TARGET_X86_AES
    inline void aes_cbc_mac_x86_r(const AesX86Key& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        __m128i c = load128(chain);
        for (; n > 0; --n) {
            __m128i s = _mm_xor_si128(c, _mm_xor_si128(load128(in), rk[0]));
            for (unsigned r = 1; r < Rounds; ++r) {
                s = _mm_aesenc_si128(s, rk[r]);
            }
            c = _mm_aesenclast_si128(s, rk[Rounds]);
            in += 16;
        }
        store128(chain, c);
        secure_zero_object(rk);
    }

    SGCL_TARGET_X86_AES
    inline void aes_cbc_mac_x86(const AesX86Key& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept {
        switch (k.rounds) {
            case 10: aes_cbc_mac_x86_r<10>(k, chain, in, n); break;
            case 12: aes_cbc_mac_x86_r<12>(k, chain, in, n); break;
            default: aes_cbc_mac_x86_r<14>(k, chain, in, n); break;
        }
    }

    // n whole blocks of CCM on AES-NI, as the arm64 road: eight counter
    // blocks through the rounds together, then the eight plaintext blocks
    // through the chain, so that the out-of-order core runs the next
    // batch's keystream beside this batch's chain
    template<unsigned Rounds, bool Encrypt>
    SGCL_TARGET_X86_AES
    inline void aes_ccm_blocks_x86_r(const AesX86Key& k, Counter& ctr, unsigned char* chain, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        __m128i c = load128(chain);
        auto mac = [&](__m128i p) SGCL_INLINE_X86_AES {
            __m128i s = _mm_xor_si128(c, _mm_xor_si128(p, rk[0]));
            for (unsigned r = 1; r < Rounds; ++r) {
                s = _mm_aesenc_si128(s, rk[r]);
            }
            c = _mm_aesenclast_si128(s, rk[Rounds]);
        };
        while (n >= 8) {
            __m128i b[8];
            counter_blocks8_x86<false>(ctr, b);
            aes_encrypt8_x86<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                const __m128i x = load128(in + 16 * i);
                const __m128i y = _mm_xor_si128(x, b[i]);
                store128(out + 16 * i, y);
                mac(Encrypt ? x : y);
            }
            ctr = counter_add<false>(ctr, 8);
            in += 128;
            out += 128;
            n -= 8;
        }
        for (; n > 0; --n) {
            const __m128i s = aes_encrypt_x(rk, Rounds, counter_vector_x86(ctr));
            const __m128i x = load128(in);
            const __m128i y = _mm_xor_si128(x, s);
            store128(out, y);
            mac(Encrypt ? x : y);
            ctr = counter_add<false>(ctr, 1);
            in += 16;
            out += 16;
        }
        store128(chain, c);
        secure_zero_object(rk);   // plain stores into a dying array are dead: the compiler drops them
    }

    template<bool Encrypt>
    SGCL_TARGET_X86_AES
    inline void aes_ccm_blocks_x86(const AesX86Key& k, Counter& ctr, unsigned char* chain, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        switch (k.rounds) {
            case 10: aes_ccm_blocks_x86_r<10, Encrypt>(k, ctr, chain, in, out, n); break;
            case 12: aes_ccm_blocks_x86_r<12, Encrypt>(k, ctr, chain, in, out, n); break;
            default: aes_ccm_blocks_x86_r<14, Encrypt>(k, ctr, chain, in, out, n); break;
        }
    }

    SGCL_INLINE_X86_AES
    inline __m128i xts_double_x86(__m128i t) noexcept {
        const __m128i poly = _mm_set_epi64x(1, 0x87);
        __m128i carry = _mm_srli_epi64(t, 63);
        carry = _mm_shuffle_epi32(carry, 0x4e);   // the halves swapped
        const __m128i mask = _mm_sub_epi64(_mm_setzero_si128(), carry);
        return _mm_xor_si128(_mm_slli_epi64(t, 1), _mm_and_si128(mask, poly));
    }

    template<unsigned Rounds, bool Encrypt>
    SGCL_TARGET_X86_AES
    inline void aes_xts_blocks_x86_r(const __m128i* keys, unsigned char* tweak, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = keys[r];
        }
        uint64_t lo = load_le64(tweak), hi = load_le64(tweak + 8);
        while (n >= 8) {
            __m128i b[8], tw[8];
            for (int i = 0; i < 8; ++i) {
                tw[i] = _mm_set_epi64x(int64_t(hi), int64_t(lo));
                xts_double(lo, hi);
                b[i] = _mm_xor_si128(load128(in + 16 * i), tw[i]);
            }
            if constexpr (Encrypt) {
                aes_encrypt8_x86<Rounds>(rk, b);
            } else {
                aes_decrypt8_x86<Rounds>(rk, b);
            }
            for (int i = 0; i < 8; ++i) {
                store128(out + 16 * i, _mm_xor_si128(b[i], tw[i]));
            }
            in += 128;
            out += 128;
            n -= 8;
        }
        __m128i t = _mm_set_epi64x(int64_t(hi), int64_t(lo));
        for (; n > 0; --n) {
            __m128i s = _mm_xor_si128(_mm_xor_si128(load128(in), t), rk[0]);
            for (unsigned r = 1; r < Rounds; ++r) {
                s = Encrypt ? _mm_aesenc_si128(s, rk[r]) : _mm_aesdec_si128(s, rk[r]);
            }
            s = Encrypt ? _mm_aesenclast_si128(s, rk[Rounds]) : _mm_aesdeclast_si128(s, rk[Rounds]);
            store128(out, _mm_xor_si128(s, t));
            t = xts_double_x86(t);
            in += 16;
            out += 16;
        }
        store128(tweak, t);
        secure_zero_object(rk);
    }

    template<bool Encrypt>
    SGCL_TARGET_X86_AES
    inline void aes_xts_blocks_x86(const __m128i* keys, unsigned rounds, unsigned char* tweak, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        switch (rounds) {
            case 10: aes_xts_blocks_x86_r<10, Encrypt>(keys, tweak, in, out, n); break;
            case 12: aes_xts_blocks_x86_r<12, Encrypt>(keys, tweak, in, out, n); break;
            default: aes_xts_blocks_x86_r<14, Encrypt>(keys, tweak, in, out, n); break;
        }
    }

    template<unsigned Rounds>
    SGCL_TARGET_X86_AES
    inline void aes_ctr32le_x86_r(const AesX86Key& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.rk[r];
        }
        __m128i v = load128(counter);
        const __m128i one = _mm_set_epi32(0, 0, 0, 1);
        while (n >= 8) {
            __m128i b[8];
            for (int i = 0; i < 8; ++i) {
                b[i] = v;
                v = _mm_add_epi32(v, one);
            }
            aes_encrypt8_x86<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                store128(out + 16 * i, _mm_xor_si128(load128(in + 16 * i), b[i]));
            }
            in += 128;
            out += 128;
            n -= 8;
        }
        for (; n > 0; --n) {
            store128(out, _mm_xor_si128(load128(in), aes_encrypt_x(rk, Rounds, v)));
            v = _mm_add_epi32(v, one);
            in += 16;
            out += 16;
        }
        store128(counter, v);
        secure_zero_object(rk);
    }

    SGCL_TARGET_X86_AES
    inline void aes_ctr32le_x86(const AesX86Key& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        switch (k.rounds) {
            case 10: aes_ctr32le_x86_r<10>(k, counter, in, out, n); break;
            case 12: aes_ctr32le_x86_r<12>(k, counter, in, out, n); break;
            default: aes_ctr32le_x86_r<14>(k, counter, in, out, n); break;
        }
    }
#endif

    // The portable roads: the bitsliced cipher, four blocks at a time where
    // the blocks are independent
    SGCL_API void aes_cbc_mac_portable(const AesPortableKey& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept;

    template<bool Encrypt>
    inline void aes_xts_blocks_portable(const AesPortableKey& k, unsigned char* tweak, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        unsigned char b[64] = {}, tw[64];
        uint64_t lo = load_le64(tweak), hi = load_le64(tweak + 8);
        while (n > 0) {
            const size_t m = n < 4 ? n : 4;
            for (size_t i = 0; i < m; ++i) {
                store_le64(tw + 16 * i, lo);
                store_le64(tw + 16 * i + 8, hi);
                xts_double(lo, hi);
                for (int j = 0; j < 16; ++j) {
                    b[16 * i + j] = (unsigned char)(in[16 * i + j] ^ tw[16 * i + j]);
                }
            }
            if constexpr (Encrypt) {
                aes_portable_encrypt4(k, b, b);
            } else {
                aes_portable_decrypt4(k, b, b);
            }
            for (size_t i = 0; i < 16 * m; ++i) {
                out[i] = (unsigned char)(b[i] ^ tw[i]);
            }
            in += 16 * m;
            out += 16 * m;
            n -= m;
        }
        store_le64(tweak, lo);
        store_le64(tweak + 8, hi);
        secure_zero(b, sizeof b);
        secure_zero(tw, sizeof tw);
    }

    SGCL_API void aes_ctr32le_portable(const AesPortableKey& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept;

    // n whole blocks through the CBC-MAC chain (no output)
    SGCL_INLINE_HOT void aes_cbc_mac(const AesEncryptKey& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (k.path == AesPath::arm64) {
            aes_cbc_mac_arm64(k.arm64, chain, in, n);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (k.path == AesPath::x86) {
            aes_cbc_mac_x86(k.x86, chain, in, n);
            return;
        }
#endif
        aes_cbc_mac_portable(k.portable, chain, in, n);
    }

    // n whole blocks of CCM (see the arm64 and x86 roads); elsewhere the
    // keystream and the chain one after the other
    template<bool Encrypt>
    SGCL_INLINE_HOT void aes_ccm_blocks(const AesEncryptKey& k, Counter& ctr, unsigned char* chain, const unsigned char* in, unsigned char* out, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (k.path == AesPath::arm64) {
            aes_ccm_blocks_arm64<Encrypt>(k.arm64, ctr, chain, in, out, n);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (k.path == AesPath::x86) {
            aes_ccm_blocks_x86<Encrypt>(k.x86, ctr, chain, in, out, n);
            return;
        }
#endif
        if constexpr (Encrypt) {
            aes_cbc_mac(k, chain, in, n);
            aes_ctr_blocks<false>(k, ctr, in, out, n);
        } else {
            aes_ctr_blocks<false>(k, ctr, in, out, n);
            aes_cbc_mac(k, chain, out, n);
        }
    }

    // The two keys of XTS: the data's (with its inverse cipher) and the
    // tweak's
    struct XtsKey {
        AesEncryptKey data;
        AesDecryptKey data_decrypt;
        AesEncryptKey tweak;
    };

    template<bool Encrypt>
    SGCL_INLINE_HOT void aes_xts_blocks(const XtsKey& k, unsigned char* tweak, const unsigned char* in, unsigned char* out, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (k.data.path == AesPath::arm64) {
            aes_xts_blocks_arm64<Encrypt>(Encrypt ? k.data.arm64.rk.data() : k.data_decrypt.arm64.rk.data(), k.data.rounds, tweak, in, out, n);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (k.data.path == AesPath::x86) {
            aes_xts_blocks_x86<Encrypt>(Encrypt ? k.data.x86.rk.data() : k.data_decrypt.x86.rk.data(), k.data.rounds, tweak, in, out, n);
            return;
        }
#endif
        aes_xts_blocks_portable<Encrypt>(k.data.portable, tweak, in, out, n);
    }

    SGCL_INLINE_HOT void aes_ctr32le_blocks(const AesEncryptKey& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (k.path == AesPath::arm64) {
            aes_ctr32le_arm64(k.arm64, counter, in, out, n);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (k.path == AesPath::x86) {
            aes_ctr32le_x86(k.x86, counter, in, out, n);
            return;
        }
#endif
        aes_ctr32le_portable(k.portable, counter, in, out, n);
    }
}
