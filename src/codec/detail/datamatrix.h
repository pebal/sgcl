//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <src/codec/detail/barcode_linear.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

// Data Matrix ECC 200 (ISO/IEC 16022): the data in ASCII encodation (a
// pair of digits a codeword, 128..255 behind an upper shift), padded with
// the 253-state randomized pads, Reed–Solomon over GF(256) of x^8 + x^5 +
// x^3 + x^2 + 1 in the symbol's interleaved blocks, the codewords placed in
// the mapping matrix by the standard's diagonal "utah" order with its four
// corner cases, the matrix cut into data regions inside their finder
// patterns (a solid L left and below, a clock track above and right).
namespace sgcl::inline v1::codec::detail {
    struct DataMatrixSize {
        uint16_t rows, cols;              // the symbol, modules
        uint8_t region_rows, region_cols; // a data region's modules
        uint8_t regions_down, regions_across;
        uint16_t data, ecc;               // codewords
        uint8_t blocks;
    };

    // The square symbols of ECC 200 (Table 7), from the smallest
    inline constexpr DataMatrixSize DataMatrixSizes[] = {
        {10, 10, 8, 8, 1, 1, 3, 5, 1},         {12, 12, 10, 10, 1, 1, 5, 7, 1},       {14, 14, 12, 12, 1, 1, 8, 10, 1},
        {16, 16, 14, 14, 1, 1, 12, 12, 1},     {18, 18, 16, 16, 1, 1, 18, 14, 1},     {20, 20, 18, 18, 1, 1, 22, 18, 1},
        {22, 22, 20, 20, 1, 1, 30, 20, 1},     {24, 24, 22, 22, 1, 1, 36, 24, 1},     {26, 26, 24, 24, 1, 1, 44, 28, 1},
        {32, 32, 14, 14, 2, 2, 62, 36, 1},     {36, 36, 16, 16, 2, 2, 86, 42, 1},     {40, 40, 18, 18, 2, 2, 114, 48, 1},
        {44, 44, 20, 20, 2, 2, 144, 56, 1},    {48, 48, 22, 22, 2, 2, 174, 68, 1},    {52, 52, 24, 24, 2, 2, 204, 84, 2},
        {64, 64, 14, 14, 4, 4, 280, 112, 2},   {72, 72, 16, 16, 4, 4, 368, 144, 4},   {80, 80, 18, 18, 4, 4, 456, 192, 4},
        {88, 88, 20, 20, 4, 4, 576, 224, 4},   {96, 96, 22, 22, 4, 4, 696, 272, 4},   {104, 104, 24, 24, 4, 4, 816, 336, 6},
        {120, 120, 18, 18, 6, 6, 1050, 408, 6}, {132, 132, 20, 20, 6, 6, 1304, 496, 8}, {144, 144, 22, 22, 6, 6, 1558, 620, 10},
    };

    // The rectangular symbols of ECC 200 (Table 7), which reading takes and
    // the writer does not choose
    inline constexpr DataMatrixSize DataMatrixRectSizes[] = {
        {8, 18, 6, 16, 1, 1, 5, 7, 1},   {8, 32, 6, 14, 1, 2, 10, 11, 1},  {12, 26, 10, 24, 1, 1, 16, 14, 1},
        {12, 36, 10, 16, 1, 2, 22, 18, 1}, {16, 36, 14, 16, 1, 2, 32, 24, 1}, {16, 48, 14, 22, 1, 2, 49, 28, 1},
    };

    // The rectangular extensions (DMRE, ISO/IEC 21471:2020), read only; each
    // entry checked for consistency (the mapping matrix's bits / 8 = data +
    // check codewords), held to the writer's placement in the tests (no
    // reader on the machine takes DMRE)
    inline constexpr DataMatrixSize DataMatrixDmreSizes[] = {
        {8, 48, 6, 22, 1, 2, 18, 15, 1},    {8, 64, 6, 14, 1, 4, 24, 18, 1},    {8, 80, 6, 18, 1, 4, 32, 22, 1},
        {8, 96, 6, 22, 1, 4, 38, 28, 1},    {8, 120, 6, 18, 1, 6, 49, 32, 1},   {8, 144, 6, 22, 1, 6, 63, 36, 1},
        {12, 64, 10, 14, 1, 4, 43, 27, 1},  {12, 88, 10, 20, 1, 4, 64, 36, 1},  {16, 64, 14, 14, 1, 4, 62, 36, 1},
        {20, 36, 18, 16, 1, 2, 44, 28, 1},  {20, 44, 18, 20, 1, 2, 56, 34, 1},  {20, 64, 18, 14, 1, 4, 84, 42, 1},
        {22, 48, 20, 22, 1, 2, 72, 38, 1},  {24, 48, 22, 22, 1, 2, 80, 41, 1},  {24, 64, 22, 14, 1, 4, 108, 46, 1},
        {26, 40, 24, 18, 1, 2, 70, 38, 1},  {26, 48, 24, 22, 1, 2, 90, 42, 1},  {26, 64, 24, 14, 1, 4, 118, 50, 1},
    };

    // The size of a symbol of rows × cols modules, any of the three lists; null for none
    SGCL_API const DataMatrixSize* datamatrix_size(unsigned rows, unsigned cols) noexcept;

    // Where check word i of block b lies among a symbol's codewords: the
    // whole stream, data and check words alike, is interleaved a codeword
    // a block in turn (codeword k of block k mod blocks), so the check words
    // continue the turn where the data ended. Where the data words are a
    // multiple of the blocks (every size but 144 × 144, whose 1558 data words
    // leave its check words starting at block 8) that is data + b + i × blocks
    SGCL_INLINE_HOT size_t datamatrix_check_at(const DataMatrixSize& z, size_t b, size_t i) noexcept {
        const size_t blocks = z.blocks;
        return size_t(z.data) + (b + blocks - size_t(z.data) % blocks) % blocks + i * blocks;
    }

    // ASCII encodation (5.2.3): digits in pairs (130 + the pair), a
    // character as its value + 1, 128..255 as 235 and value - 127
    SGCL_API std::vector<unsigned> datamatrix_ascii(const std::string& data);

    // The mapping matrix's modules (Annex F): each the codeword (1-based)
    // and its bit (1 the most significant), 0 for none yet
    class DataMatrixPlacement {
    public:
        SGCL_API DataMatrixPlacement(int nrow, int ncol);

        static constexpr uint32_t Dark = 0xFFFFFFFFu;

        // What module (row, col) of the mapping matrix holds: its codeword
        // (1-based) << 3 | its bit (0 the most significant), Dark for the
        // fixed corner's modules, 0 for none
        SGCL_INLINE_HOT uint32_t at(int row, int col) const noexcept {
            return _at[size_t(row) * _ncol + size_t(col)];
        }

        // Whether module (row, col) is dark for the codewords
        SGCL_API bool dark(int row, int col, const std::vector<unsigned>& cw) const noexcept;

    private:
        SGCL_API void _module(int row, int col, int chr, int bit) noexcept;

        SGCL_API void _utah(int row, int col, int chr) noexcept;

        SGCL_API void _corner1(int chr) noexcept;

        SGCL_API void _corner2(int chr) noexcept;

        SGCL_API void _corner3(int chr) noexcept;

        SGCL_API void _corner4(int chr) noexcept;

        int _nrow, _ncol;
        std::vector<uint32_t> _at;
    };

    // The codewords of a symbol: the data padded (the first pad 129, the
    // next 253-state randomized, 5.2.3), then each block's check words, the
    // blocks interleaved a codeword at a time
    SGCL_API std::vector<unsigned> datamatrix_codewords(std::vector<unsigned> data, const DataMatrixSize& z);

    // The symbol of a size's codewords (data and check, interleaved): the
    // mapping matrix placed, cut into its regions inside their finder
    // patterns. What the writer draws and what a reader rebuilds
    SGCL_API BarcodeSymbol datamatrix_symbol(const std::vector<unsigned>& all, const DataMatrixSize& z);

    // GS1 DataMatrix: element strings "(AI)data…" as FNC1 (232) first and
    // after each of a variable length but the last, the rest in ASCII
    // encodation
    SGCL_API std::vector<unsigned> datamatrix_gs1_ascii(const std::vector<int>& elements);

    // The smallest square symbol of codewords, or too_large
    SGCL_API expected<BarcodeSymbol, error> datamatrix_of(const std::vector<unsigned>& cw);

    // The most bytes any symbol holds: the largest square's data codewords
    // (144 x 144, 1558), two digits a codeword in the densest form ASCII
    // encodation has (DESIGN 1009). More is refused at entry, errc::too_large,
    // before the text is copied or turned into codewords
    inline constexpr size_t DataMatrixMostBytes = 2 * size_t(DataMatrixSizes[std::size(DataMatrixSizes) - 1].data);

    // GS1 DataMatrix's text: an element string "(AI)data" is its data
    // characters and two parentheses, at least five characters for three of
    // data, so a text past DataMatrixMostBytes x 5 / 3 holds more than any
    // symbol whatever it is
    inline constexpr size_t DataMatrixGs1MostText = DataMatrixMostBytes * 5 / 3;

    inline error datamatrix_too_large() noexcept {
        return error(errc::too_large, 0, string("barcode: more data than a Data Matrix of 144 x 144 holds"));
    }

    SGCL_API expected<BarcodeSymbol, error> datamatrix_encode(const std::string& data);

    // GS1 DataMatrix of element strings as gs1_128 takes them
    SGCL_API expected<BarcodeSymbol, error> datamatrix_gs1_encode(std::string_view text);
}
