//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/barcode_linear.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// PDF417 (ISO/IEC 15438): the data compacted into codewords of 0..928 — text
// (two characters of 30 values a codeword, in four sub-modes), bytes (six
// in five codewords of base 900) and digits (up to 44 in 15 codewords of
// base 900) — behind a length descriptor, padded with 900, then Reed–Solomon
// over GF(929) with the generator the product of (x - 3^i), i = 1..2^(level+1);
// rows of a start pattern, a left row indicator (the rows, the columns and the
// level, spread over three rows), the data codewords, a right row indicator
// and a stop pattern, each codeword drawn in its row's cluster (0, 3, 6) as 17
// modules of four bars and four spaces. Compact PDF417 leaves out the right
// indicator and ends the stop pattern at its first bar.
namespace sgcl::inline v1::codec::detail {
    namespace pdf417 {
        inline constexpr unsigned Prime = 929;
        inline constexpr unsigned TextLatch = 900, ByteLatch = 901, NumericLatch = 902, ByteLatch6 = 924, Pad = 900;

        enum Sub : int { Alpha, Lower, Mixed, Punct };

        // A text character's value in each sub-mode, -1 where it has none
        SGCL_API int mixed_value(unsigned c) noexcept;

        SGCL_API int punct_value(unsigned c) noexcept;

        SGCL_INLINE_HOT bool is_text(unsigned c) noexcept {
            return (c >= 32 && c <= 126) || c == '\t' || c == '\n' || c == '\r';
        }

        SGCL_INLINE_HOT bool is_digit(unsigned c) noexcept {
            return c >= '0' && c <= '9';
        }

        // Text compaction of data[from, to) in sub-mode `sub` (kept across
        // the call), its values paired into codewords
        SGCL_API void text(const std::vector<uint8_t>& d, size_t from, size_t to, int& sub, std::vector<unsigned>& out);

        // Byte compaction: six bytes in five codewords, the rest one each
        SGCL_API void bytes(const std::vector<uint8_t>& d, size_t from, size_t to, std::vector<unsigned>& out);

        // Numeric compaction: groups of up to 44 digits, each with a 1
        // before it read as a number in base 900
        SGCL_API void digits(const std::vector<uint8_t>& d, size_t from, size_t to, std::vector<unsigned>& out);

        // The data as codewords: digits in runs of 13 and more, text in runs
        // of 5 and more (or any text while in text compaction), bytes for the
        // rest; the symbol starts in text compaction, sub-mode Alpha, and
        // every latch to text starts there again
        SGCL_API std::vector<unsigned> compact_data(const std::vector<uint8_t>& d);

        // The check codewords of data: the remainder of data · x^k by the
        // generator, negated, highest first
        SGCL_API std::vector<unsigned> check(const std::vector<unsigned>& data, size_t k);

        // The standard's recommended level for a count of data codewords
        inline int recommended_level(size_t n) noexcept {
            return n <= 40 ? 2 : n <= 160 ? 3 : n <= 320 ? 4 : 5;
        }
    }

    // The symbol of its codewords (all of them, the checks last) in rows ×
    // cols at a level: each row the start pattern, the left row indicator,
    // the codewords in the row's cluster, the right indicator and the stop
    // pattern (compact: one bar). What the writer draws and a reader rebuilds
    SGCL_API BarcodeSymbol pdf417_symbol(const std::vector<unsigned>& all, uint32_t rows, uint32_t cols, int level, bool compact);

    // The symbol of data, or errc::too_large past 928 codewords (or past 90
    // rows of the columns asked)
    SGCL_API expected<BarcodeSymbol, error> pdf417_encode(const std::vector<uint8_t>& data, const Pdf417Options& o, std::string text);
}
