//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The forward match length of every LZ encoder of the module (LZ4, zstd,
// brotli, snappy, DEFLATE, LZMA): eight bytes a word, the first that differs
// found by counting the trailing zero bits of the XOR, then bytes. A word
// settles a short match in one load pair, XOR and branch on the integer side.
// Sixteen bytes a step by NEON (cmeq, vshrn, a move to an integer register)
// was faster in a loop of independent calls but slower inside the encoders,
// whose next step waits on the length (M2, 2026-10-15, 2 runs a side, MB/s,
// NEON then words): lz4 level 1 559 -> 617, snappy 605 -> 706, zstd 3
// 315 -> 331, zstd 19 3.57 -> 4.04, brotli 11 3.22 -> 3.58, lzma 6
// 3.63 -> 3.83, DEFLATE 1 265 -> 322 (DEFLATE had the NEON step before);
// on inputs whose matches average 64 and 256 bytes words still win by
// 1-10 % against a first word followed by NEON steps. The SSE2 step went
// with it (x86 to be measured on the x86 machine).
namespace sgcl::inline v1::compress::detail {
    SGCL_INLINE_HOT uint64_t match_word(const uint8_t* p) noexcept {
        uint64_t v;
        std::memcpy(&v, p, 8);
        return v;
    }

    // The bytes of a and b equal from len on, up to limit (len <= limit)
    SGCL_INLINE_HOT size_t match_count(const uint8_t* a, const uint8_t* b, size_t len, size_t limit) noexcept {
        while (len + 8 <= limit) {
            if (const uint64_t d = match_word(a + len) ^ match_word(b + len)) {
                if constexpr (std::endian::native == std::endian::little) {
                    return len + size_t(std::countr_zero(d) >> 3);
                } else {
                    return len + size_t(std::countl_zero(d) >> 3);
                }
            }
            len += 8;
        }
        while (len < limit && a[len] == b[len]) {
            ++len;
        }
        return len;
    }

    // Where the 32-bit positions of an LZ encoder's tables (LZ4, zstd,
    // brotli) lie in memory: the position `index` is the byte at `at`, a byte
    // of the buffer at or before every position the call reads. A pointer
    // is made only for a position at or past `index`, and stays inside the
    // buffer; no pointer is ever made to where position 0 would lie, which
    // may be before the buffer, before address 0 or past the address space
    // (C++ [expr.add]: undefined, and reported by the sanitizer's
    // pointer-overflow check where the heap lies low, as in a Linux non-PIE
    // or static program)
    struct MatchOrigin {
        const uint8_t* at = nullptr;
        uint32_t index = 0;

        // The history from low on of a stretch at src whose first position
        // is start; history before position 0 (the tables shifted down past
        // it) is out of reach and left out
        SGCL_INLINE_HOT static MatchOrigin history(const uint8_t* low, const uint8_t* src, uint32_t start) noexcept {
            const size_t back = size_t(src - low);
            return back <= start ? MatchOrigin{low, start - uint32_t(back)} : MatchOrigin{src - start, 0};
        }

        // The byte of position i (i >= index): at plus the 32-bit
        // difference, never at less index plus i, which would pass through
        // where position 0 lies (a loop that tests i >= index may compute
        // the difference once for both, as Lz4Fast does)
        SGCL_INLINE_HOT const uint8_t* ptr(uint32_t i) const noexcept {
            return at + (i - index);
        }

        // The position of the byte p (p >= at): index + (p - at), taken as
        // the low 32 bits of p's address less those of at's, less index —
        // addresses read as integers, never made back into pointers — so
        // that a loop subtracts once, at's part hoisted out of it, where
        // index + uint32_t(p - at) subtracts and adds (a step more a
        // position probed). Exact: p - at stays below 2^31, as the
        // positions do
        SGCL_INLINE_HOT uint32_t of(const uint8_t* p) const noexcept {
            return uint32_t(reinterpret_cast<uintptr_t>(p)) - (uint32_t(reinterpret_cast<uintptr_t>(at)) - index);
        }
    };
}
