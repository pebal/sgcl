//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The whole blocks of base64 and hex (sgcl/encoding/detail/radix.h) sixteen
// groups a step with NEON. The alphabet stays a value: a character is a
// lookup of its value in the codec's own table of 64 (tbl over four
// registers), a byte back is a lookup in the first 128 entries of its table
// of values (two such lookups: the bytes from 128 up are outside every
// alphabet). The structure loads and stores of three and four registers
// take the groups apart and put them together, so no shuffle is needed.
// Elsewhere the functions do nothing and the codecs' word loops do it all.
#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/detail/radix.h>

#include <cstddef>
#include <cstdint>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define SGCL_RADIX_NEON 1
#endif

namespace sgcl::inline v1::encoding::detail {
#if defined(SGCL_RADIX_NEON)
    namespace {
        // The values of sixteen characters through the first 128 entries
        // of a table of values; a lane with the high bit set is a character
        // outside the alphabet (Invalid there, or a byte of 128 and up)
        SGCL_INLINE_HOT uint8x16_t values_of(uint8x16_t c, const uint8x16x4_t& low, const uint8x16x4_t& high) noexcept {
            uint8x16_t v = vqtbl4q_u8(low, c);
            v = vqtbx4q_u8(v, high, vsubq_u8(c, vdupq_n_u8(64)));
            return vorrq_u8(v, vcgeq_u8(c, vdupq_n_u8(128)));
        }

        uint8x16x4_t table64(const uint8_t* t) noexcept {
            return {{vld1q_u8(t), vld1q_u8(t + 16), vld1q_u8(t + 32), vld1q_u8(t + 48)}};
        }
    }
#endif

    size_t base64_encode_blocks([[maybe_unused]] const char* symbols, [[maybe_unused]] const uint8_t* in,
                              [[maybe_unused]] size_t blocks, [[maybe_unused]] char* out) noexcept {
#if defined(SGCL_RADIX_NEON)
        const uint8x16x4_t table = table64(reinterpret_cast<const uint8_t*>(symbols));
        const uint8x16_t six = vdupq_n_u8(63);
        for (size_t k = 0; k < blocks; ++k) {
            // sixteen groups of three bytes, each byte of a group in its own register
            uint8x16x3_t b = vld3q_u8(in);
            uint8x16x4_t c;
            c.val[0] = vshrq_n_u8(b.val[0], 2);
            c.val[1] = vandq_u8(vorrq_u8(vshlq_n_u8(b.val[0], 4), vshrq_n_u8(b.val[1], 4)), six);
            c.val[2] = vandq_u8(vorrq_u8(vshlq_n_u8(b.val[1], 2), vshrq_n_u8(b.val[2], 6)), six);
            c.val[3] = vandq_u8(b.val[2], six);
            for (auto& v : c.val) {
                v = vqtbl4q_u8(table, v);
            }
            vst4q_u8(reinterpret_cast<uint8_t*>(out), c);
            in += 48;
            out += 64;
        }
        return blocks;
#else
        return 0;
#endif
    }

    size_t base64_decode_blocks([[maybe_unused]] const uint8_t* values, [[maybe_unused]] const char* in,
                                [[maybe_unused]] size_t blocks, [[maybe_unused]] uint8_t* out) noexcept {
#if defined(SGCL_RADIX_NEON)
        const uint8x16x4_t low = table64(values), high = table64(values + 64);
        for (size_t k = 0; k < blocks; ++k) {
            uint8x16x4_t c = vld4q_u8(reinterpret_cast<const uint8_t*>(in));
            uint8x16_t v0 = values_of(c.val[0], low, high), v1 = values_of(c.val[1], low, high);
            uint8x16_t v2 = values_of(c.val[2], low, high), v3 = values_of(c.val[3], low, high);
            // a character outside the alphabet: the block is the word loop's
            if (vmaxvq_u8(vorrq_u8(vorrq_u8(v0, v1), vorrq_u8(v2, v3))) & 0x80) {
                return k;
            }
            uint8x16x3_t b;
            b.val[0] = vorrq_u8(vshlq_n_u8(v0, 2), vshrq_n_u8(v1, 4));
            b.val[1] = vorrq_u8(vshlq_n_u8(v1, 4), vshrq_n_u8(v2, 2));
            b.val[2] = vorrq_u8(vshlq_n_u8(v2, 6), v3);
            vst3q_u8(out, b);
            in += 64;
            out += 48;
        }
        return blocks;
#else
        return 0;
#endif
    }

    size_t hex_encode_blocks([[maybe_unused]] const char* symbols, [[maybe_unused]] const uint8_t* in,
                           [[maybe_unused]] size_t blocks, [[maybe_unused]] char* out) noexcept {
#if defined(SGCL_RADIX_NEON)
        const uint8x16_t table = vld1q_u8(reinterpret_cast<const uint8_t*>(symbols));
        for (size_t k = 0; k < blocks; ++k) {
            uint8x16_t b = vld1q_u8(in);
            uint8x16x2_t c;
            c.val[0] = vqtbl1q_u8(table, vshrq_n_u8(b, 4));
            c.val[1] = vqtbl1q_u8(table, vandq_u8(b, vdupq_n_u8(15)));
            vst2q_u8(reinterpret_cast<uint8_t*>(out), c);
            in += 16;
            out += 32;
        }
        return blocks;
#else
        return 0;
#endif
    }

    size_t hex_decode_blocks([[maybe_unused]] const uint8_t* values, [[maybe_unused]] const char* in,
                             [[maybe_unused]] size_t blocks, [[maybe_unused]] uint8_t* out) noexcept {
#if defined(SGCL_RADIX_NEON)
        const uint8x16x4_t low = table64(values), high = table64(values + 64);
        for (size_t k = 0; k < blocks; ++k) {
            uint8x16x2_t c = vld2q_u8(reinterpret_cast<const uint8_t*>(in));
            uint8x16_t hi = values_of(c.val[0], low, high), lo = values_of(c.val[1], low, high);
            if (vmaxvq_u8(vorrq_u8(hi, lo)) & 0x80) {
                return k;
            }
            vst1q_u8(out, vorrq_u8(vshlq_n_u8(hi, 4), lo));
            in += 32;
            out += 16;
        }
        return blocks;
#else
        return 0;
#endif
    }
}
