//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/qr.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/qr_decoder.h>
#include <src/codec/detail/qr_encoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_image.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// Micro QR (ISO/IEC 18004:2015, M1..M4): one finder pattern, timing patterns
// along the top row and the left column, 15 bits of format (the symbol's
// number and one of four masks, BCH(15,5) XOR 0x4445), the data in QR's
// zigzag over the right columns, Reed–Solomon over QR's field in one block
// (M1: two words that only detect), M1 and M3's last data codeword four
// bits; the modes with shorter indicators and counts (M1 numeric only, M2
// numeric and alphanumeric, M3 and M4 byte and Kanji too).
namespace sgcl::inline v1::codec::detail {
    // A version and level's data bits and check codewords; 0 where the
    // version has no such level
    struct QrMicroCapacity {
        int data_bits;
        int ecc;
    };

    // [version 1..4][low, medium, quartile, (high), detection]
    SGCL_API QrMicroCapacity qr_micro_capacity(int v, QrLevel l) noexcept;

    // The symbol number of the format information: M1, M2-L, M2-M, M3-L,
    // M3-M, M4-L, M4-M, M4-Q
    SGCL_API int qr_micro_number(int v, QrLevel l) noexcept;

    SGCL_API void qr_micro_of_number(int n, int& v, QrLevel& l) noexcept;

    // The mode indicator's bits and a mode's count bits by version (0: the
    // version has no such mode)
    SGCL_INLINE_HOT int qr_micro_mode_bits(int v) noexcept {
        return v - 1;
    }

    SGCL_INLINE_HOT int qr_micro_count_bits(QrMode m, int v) noexcept {
        switch (m) {
            case QrMode::numeric: return v + 2;
            case QrMode::alphanumeric: return v >= 2 ? v + 1 : 0;
            case QrMode::byte: return v >= 3 ? v + 1 : 0;
            case QrMode::kanji: return v >= 3 ? v : 0;
            default: return 0;
        }
    }

    // Micro QR's four masks: QR's 1, 4, 6, 7 (i the row, j the column)
    SGCL_INLINE_HOT bool qr_micro_flips(int m, int x, int y) noexcept {
        static constexpr int Qr[4] = {1, 4, 6, 7};
        return QrSymbol::flips(Qr[m], x, y);
    }

    // The function modules of a size: the finder and its separator, the
    // timing row and column, the format area
    SGCL_INLINE_HOT bool qr_micro_function(int x, int y) noexcept {
        return (x <= 8 && y <= 8) || x == 0 || y == 0;
    }

    // The data modules in the zigzag's order: pairs of columns from the
    // right, up and down, column 0 being the timing pattern
    SGCL_API std::vector<uint32_t> qr_micro_positions(int size);

    // The format word of a symbol number and mask
    SGCL_INLINE_HOT uint32_t qr_micro_format(int number, int mask) noexcept {
        const uint32_t data = uint32_t(number) << 2 | uint32_t(mask);
        uint32_t rem = data;
        for (int i = 0; i < 10; ++i) {
            rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        }
        return ((data << 10) | rem) ^ 0x4445;
    }

    // Where the format's bit i (14 the first) lies: row 8 from column 1,
    // then column 8 from row 7 up
    SGCL_INLINE_HOT void qr_micro_format_at(int i, int& x, int& y) noexcept {
        const int k = 14 - i;   // the order they are read in
        if (k < 8) {
            x = 1 + k;
            y = 8;
        } else {
            x = 8;
            y = 15 - k;   // k 8..14: rows 7..1
        }
    }

    // A Micro QR symbol of its data codewords (the last of M1 and M3 in its
    // high four bits) at a version, level and mask (-1: chosen)
    SGCL_API void qr_micro_build(QrSymbol& s, const std::vector<uint8_t>& data, int v, QrLevel l, int forced_mask);

    // The bits of segments at a Micro version: each its indicator and count
    SGCL_API long long qr_micro_bits_of(const std::vector<QrSegment>& segs, int v) noexcept;

    // The data codewords of segments at a version and level: indicators,
    // counts, the terminator, the pads
    SGCL_API std::vector<uint8_t> qr_micro_codewords(const std::vector<QrSegment>& segs, int v, QrLevel l);

    // ---- reading -----------------------------------------------------------

    // The segments of Micro QR's data bits into `found`
    SGCL_API bool qr_micro_parse(const std::vector<uint8_t>& data, int data_bits, int v, ScanFound& found);

    // The data codewords of a sampled Micro symbol, corrected
    SGCL_API bool qr_micro_decode_grid(const std::vector<uint8_t>& m, int size, QrRead& out);

    // A finder pattern with no partners tried as a Micro symbol: its four
    // turns and mirror, the timing patterns counted for the size
    SGCL_API bool qr_micro_attempt(const ScanBits& b, const QrFinder& f, ScanBudget& budget, QrRead& out, bool& located);

    // The QR codes of an image, Model 2 and Micro: the first pass of the
    // cascade that finds any; the single finders no Model 2 symbol took
    // tried as Micro QR
    SGCL_API std::vector<QrRead> qr_read(const ScanLuma& luma, bool fast, size_t want, ScanStatus& status);
}
