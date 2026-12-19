//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstdint>

// Adler-32 (RFC 1950, section 8.2): the checksum of a zlib stream. Two sums
// modulo 65521, the largest prime below 2^16: a is one plus the bytes, b is
// the sum of every a along the way, and the checksum is b in the high half
// and a in the low.
//
// The bytes go in blocks of 32: over a block x0…x31, a grows by the sum of
// the bytes and b by 32 times the a it came in with plus Σ (32 − i)·xi,
// and both sums inside a block are independent of each other and of the
// running values. The modulo is taken once a run of blocks (173 blocks,
// 5536 bytes, the largest multiple of 32 within zlib's bound of 5552),
// where the sums still fit 32 bits: the static_assert below works out the
// worst case, every byte 0xFF and a and b one below the modulus coming in.
// The blocks are summed in src/hash/adler32.cpp, once a buffer: NEON keeps
// the 32 column sums of a run in 16-bit lanes (vaddw) beside the running
// sum (vpadal) and the sum of the sums before each block, and weighs the
// columns once a run (vmlal); SSE2 the same with psadbw and pmaddwd, runs
// of 128 blocks so that a column fits a signed 16-bit lane; elsewhere two
// plain reductions a block, which the compiler vectorizes. 2026-10-14, M2:
// 1 KB 94 -> 24 ns, 1 MB 11 -> 38 GB/s (zlib's adler32 17 GB/s). Under 32
// bytes the loop below, inline.
namespace sgcl::inline v1::hash {
    namespace detail {
        inline constexpr uint32_t AdlerModulus = 65521;
        inline constexpr size_t AdlerBlock = 32;
        inline constexpr size_t AdlerRunBlocks = 173;

        // The worst case of the sums of one run, in 64 bits
        constexpr bool adler_run_fits() noexcept {
            uint64_t blocks = AdlerRunBlocks;
            uint64_t block_sum = 255 * AdlerBlock;                                  // Σ x over a block
            uint64_t weighted = 255 * (AdlerBlock * (AdlerBlock + 1) / 2);          // Σ (32 − i)·x over a block
            uint64_t earlier = block_sum * (blocks * (blocks - 1) / 2);             // Σ over blocks of the bytes before them
            uint64_t a = AdlerModulus - 1;
            uint64_t b = AdlerModulus - 1 + AdlerBlock * (a * blocks + earlier) + weighted * blocks;
            return earlier <= UINT32_MAX && block_sum * blocks <= UINT32_MAX && weighted * blocks <= UINT32_MAX && b <= UINT32_MAX;
        }
        static_assert(adler_run_fits(), "a run of Adler-32 blocks must fit 32 bits");

        // The checksum after p[0, n), n >= 32 (src/hash/adler32.cpp)
        SGCL_API uint32_t adler_blocks(uint32_t a, uint32_t b, const unsigned char* p, size_t n) noexcept;

        SGCL_INLINE_HOT uint32_t adler_update(uint32_t a, uint32_t b, const unsigned char* p, size_t n) noexcept {
            if (n >= AdlerBlock) {
                return adler_blocks(a, b, p, n);
            }
            for (size_t i = 0; i < n; ++i) {
                a += p[i];
                b += a;
            }
            a %= AdlerModulus;
            b %= AdlerModulus;
            return (b << 16) | a;
        }
    }

    class adler32 : public mixin::hasher<adler32> {
    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 4;
        static constexpr size_t block_size = 4;

        adler32() noexcept = default;

        // Going on from the checksum of what came before. A value whose
        // halves are not below 65521 is no checksum; it is taken modulo
        SGCL_INLINE_HOT static adler32 resume(uint32_t value) noexcept {
            adler32 h;
            h._value = ((value >> 16) % detail::AdlerModulus) << 16 | ((value & 0xffff) % detail::AdlerModulus);
            return h;
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _value = detail::adler_update(_value & 0xffff, _value >> 16, detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT uint32_t value() const noexcept {
            return _value;
        }

        // The checksum as bytes, the most significant first: what zlib
        // writes at the end of a stream, and Go's Sum
        SGCL_INLINE_HOT array<byte, 4> digest() const noexcept {
            return detail::big_endian<4>(_value);
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _value = 1;
        }

        // The checksum of A followed by B, from the checksum of A, the
        // checksum of B and the length of B in bytes. Going through B from
        // A's sums instead of from (1, 0) adds a − 1 to every a of the way,
        // so a is a1 + a2 − 1 and b is b1 + b2 + |B|·(a1 − 1), modulo 65521
        static constexpr uint32_t combine(uint32_t first, uint32_t second, uint64_t second_length) noexcept {
            constexpr uint64_t m = detail::AdlerModulus;
            uint64_t a1 = (first & 0xffff) % m;
            uint64_t b1 = (first >> 16) % m;
            uint64_t a2 = (second & 0xffff) % m;
            uint64_t b2 = (second >> 16) % m;
            uint64_t n = second_length % m;
            uint64_t a = (a1 + a2 + m - 1) % m;
            uint64_t b = (b1 + b2 + n * ((a1 + m - 1) % m)) % m;
            return uint32_t(b << 16 | a);
        }

    private:
        uint32_t _value = 1;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::adler32) == 4);
    static_assert(alignof(sgcl::hash::adler32) == 4);
}
#endif
// ABI layout end
