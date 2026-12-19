//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>

// A set of bytes in the two forms a scan asks it in: 256 member bits for
// a byte at a time, and two tables of sixteen, indexed by the low and the
// high nibble of a byte, for sixteen bytes a step (a table lookup each:
// NEON's tbl, x86's pshufb). A byte is in the set when its two entries
// share a bit. The high nibbles with the same set of low nibbles form one
// group and take one bit of the eight, so the tables are exact for a set of
// at most eight such groups: every set of up to eight bytes, and most
// classes a text format or a pattern asks for (letters, digits, the
// specials of a markup, every byte above ASCII). A set past eight groups
// keeps its member bits alone and is scanned a byte at a time.
//
// Data and constexpr functions only: the scans that use it are in
// src/core/detail/text_simd.h.
namespace sgcl::inline v1::detail {
    // The nibble tables of the set `member` (256 bits); false when the set
    // has more than eight groups, the tables then not to be used
    constexpr bool nibble_tables(const uint64_t (&member)[4], uint8_t (&low)[16], uint8_t (&high)[16]) noexcept {
        // The low nibbles a high nibble h has in the set are sixteen bits
        // of the member words as they stand (byte b is bit b & 63 of word
        // b >> 6): sixteen reads, not a test of each of the 256 bytes,
        // which was most of the cost of compiling a short pattern
        // (bench_regex build +15 %)
        uint16_t groups[8] = {};
        unsigned count = 0;
        for (unsigned h = 0; h < 16; ++h) {
            high[h] = 0;
            const uint16_t lows = uint16_t(member[h >> 2] >> ((h & 3) * 16));
            if (!lows) {
                continue;
            }
            unsigned g = 0;
            while (g < count && groups[g] != lows) {
                ++g;
            }
            if (g == count) {
                if (count == 8) {
                    for (unsigned k = 0; k < 16; ++k) {
                        low[k] = high[k] = 0;
                    }
                    return false;
                }
                groups[count++] = lows;
            }
            high[h] = uint8_t(1u << g);
        }
        for (unsigned l = 0; l < 16; ++l) {
            unsigned bits = 0;
            for (unsigned g = 0; g < count; ++g) {
                bits |= ((groups[g] >> l) & 1u) << g;
            }
            low[l] = uint8_t(bits);
        }
        return true;
    }

    struct ByteClass {
        uint8_t low[16] = {};
        uint8_t high[16] = {};
        uint64_t member[4] = {};
        bool exact = false;   // whether low and high answer the set

        SGCL_INLINE_HOT constexpr bool contains(uint8_t b) const noexcept {
            return (member[b >> 6] >> (b & 63)) & 1;
        }

        constexpr void add(uint8_t b) noexcept {
            member[b >> 6] |= uint64_t(1) << (b & 63);
        }

        // The nibble tables from the member bits; once, after the last add
        constexpr void finish() noexcept {
            exact = nibble_tables(member, low, high);
        }
    };

    // The class of the bytes of a literal (its closing NUL not a member)
    template<size_t N>
    constexpr ByteClass byte_class(const char (&bytes)[N]) noexcept {
        ByteClass c;
        for (size_t k = 0; k + 1 < N; ++k) {
            c.add(uint8_t(bytes[k]));
        }
        c.finish();
        return c;
    }
}
