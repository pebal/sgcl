//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/hash/detail/crc.h>
#include <sgcl/hash/detail/crc_fold.h>

// The arm64 path of the CRCs: folding by carry-less multiplication (PMULL)
// for everything from 128 bytes up, and the CRC-32 instructions of ARMv8
// below that. It is compiled on every little-endian arm64 target, each
// function marked with the features it needs, and taken where the gate
// cpu::crypto() of sgcl/core/detail/cpu.h says the processor has them: a
// constant on macOS, whose default target promises them, one question to
// the system elsewhere. SGCL_HASH_PORTABLE takes it out, for the test that
// the two paths agree.
//
// Why folding for CRC-32 too, where there is an instruction: crc32x takes
// eight bytes a cycle at best, one after another, since each step needs the
// register the last one left. Folding keeps four independent 16-byte lanes
// in flight and multiplies each forward by a constant, which is what the
// compiler cannot find on its own in a table loop. So one loop serves all
// four CRCs, four constants apiece; the instruction is left for inputs
// under 128 bytes and for turning the last 16 bytes of a fold into a
// register. CRC-64 has no instruction, and there slicing by eight does both.
//
// The arithmetic. A lane holds 16 bytes of the message, its first eight
// bytes (a little-endian word) the higher-degree half: L0·x^64 + L1. The
// same bytes D bits later in the message are congruent, mod P, to
// L0·(x^(64+D) mod P) + L1·(x^D mod P), two products of at most 127 bits,
// which is again 16 bytes and is XORed into the lane D bits on. A
// carry-less product of two reflected words comes out one place low (bit
// m stands for x^(126-m)), so the constants are x^(D+63) and x^(D-1); for a
// 32-bit CRC they are the 32-bit remainders placed in the top half of the
// word, which is the same polynomial in a 64-bit reflected frame. The
// loop moves each lane 512 bits (four lanes of 128) on; at the end the
// first three lanes are moved 384, 256 and 128 bits onto the fourth. The
// start register goes into the first bytes: processing a message from
// register r is processing it from zero with r XORed into its first
// bytes.
#include <sgcl/core/detail/cpu.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(SGCL_CPU_ARM64) && !defined(SGCL_HASH_PORTABLE)
#define SGCL_HASH_ARM64 1

#include <arm_acle.h>
#include <arm_neon.h>

namespace sgcl::inline v1::hash::detail {
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    uint8x16_t fold_lane(uint8x16_t v, uint64_t lo, uint64_t hi) noexcept;

    // The whole 64-byte blocks of p[0, n) (n >= 64) folded into 16 bytes
    // whose CRC from a zero register is the register after them; p and n
    // are moved past the blocks, fewer than 64 bytes left
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    uint8x16_t crc_fold(uint64_t reg, const unsigned char*& p, size_t& n, const FoldKeys& k) noexcept;

    // The register after p[0, n), any n, of the model whose constants k
    // are (crc_fold.h): the register in the 64-bit reflected frame; with
    // msb_first, each byte's bits reversed on the way in (vrbit). Under 16
    // bytes the bytes go into one 16-byte block behind zeros; at 64 and
    // more four lanes; whole 16-byte blocks one lane; the last part of a
    // block shifted in by table lookups; then Barrett's reduction
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    uint64_t crc_fold_any(const CrcFoldConstants& k, uint64_t reg, const unsigned char* p, size_t n, bool msb_first) noexcept;

    // The CRC-32 instructions, IEEE or Castagnoli by the polynomial
    template<uint32_t Poly>
    struct Crc32Instructions;

    template<>
    struct Crc32Instructions<0xEDB88320u> {
        SGCL_INLINE_ARM64_CRYPTO static uint32_t word(uint32_t r, uint64_t w) noexcept { return __crc32d(r, w); }
        SGCL_INLINE_ARM64_CRYPTO static uint32_t half(uint32_t r, uint32_t w) noexcept { return __crc32w(r, w); }
        SGCL_INLINE_ARM64_CRYPTO static uint32_t quarter(uint32_t r, uint16_t w) noexcept { return __crc32h(r, w); }
        SGCL_INLINE_ARM64_CRYPTO static uint32_t byte(uint32_t r, uint8_t w) noexcept { return __crc32b(r, w); }
    };

    template<>
    struct Crc32Instructions<0x82F63B78u> {
        SGCL_INLINE_ARM64_CRYPTO static uint32_t word(uint32_t r, uint64_t w) noexcept { return __crc32cd(r, w); }
        SGCL_INLINE_ARM64_CRYPTO static uint32_t half(uint32_t r, uint32_t w) noexcept { return __crc32cw(r, w); }
        SGCL_INLINE_ARM64_CRYPTO static uint32_t quarter(uint32_t r, uint16_t w) noexcept { return __crc32ch(r, w); }
        SGCL_INLINE_ARM64_CRYPTO static uint32_t byte(uint32_t r, uint8_t w) noexcept { return __crc32cb(r, w); }
    };

    // Words of eight, then the last seven bytes as four, two and one: no
    // loop over the bytes of the end
    template<uint32_t Poly>
    SGCL_TARGET_ARM64_CRYPTO
    inline uint32_t crc32_instructions(uint32_t reg, const unsigned char* p, size_t n) noexcept {
        using I = Crc32Instructions<Poly>;
        for (; n >= 8; p += 8, n -= 8) {
            uint64_t w;
            std::memcpy(&w, p, 8);
            reg = I::word(reg, w);
        }
        if (n & 4) {
            uint32_t w;
            std::memcpy(&w, p, 4);
            reg = I::half(reg, w);
            p += 4;
        }
        if (n & 2) {
            uint16_t w;
            std::memcpy(&w, p, 2);
            reg = I::quarter(reg, w);
            p += 2;
        }
        if (n & 1) {
            reg = I::byte(reg, *p);
        }
        return reg;
    }

    template<uint32_t Poly>
    SGCL_TARGET_ARM64_CRYPTO
    inline uint32_t crc32_update_arm64(uint32_t reg, const unsigned char* p, size_t n) noexcept {
        if (n >= 128) {
            uint8x16_t v = crc_fold(reg, p, n, fold_keys<uint32_t, Poly>);
            uint64x2_t w = vreinterpretq_u64_u8(v);
            using I = Crc32Instructions<Poly>;
            reg = I::word(I::word(0, vgetq_lane_u64(w, 0)), vgetq_lane_u64(w, 1));
        }
        return crc32_instructions<Poly>(reg, p, n);
    }

    // CRC-64: slicing by eight under 32 bytes, folding to the end from
    // there (2026-10-14, M2: 16 bytes 10.3 ns slicing / 11.7 folding, 32
    // bytes 20.7 / 13.2, 127 bytes 93 / 22, 1000 bytes 64 / 42)
    template<uint64_t Poly>
    inline uint64_t crc64_update_arm64(uint64_t reg, const unsigned char* p, size_t n) noexcept {
        if (n >= 32) {
            return crc_fold_any(crc_fold_of<Poly>, reg, p, n, false);
        }
        return crc_update_portable<uint64_t, Poly>(reg, p, n);
    }
}
#endif
