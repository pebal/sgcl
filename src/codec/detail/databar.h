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

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// GS1 DataBar (ISO/IEC 24724): Omnidirectional and its layouts (Truncated,
// Stacked, Stacked Omnidirectional), Expanded (and Expanded Stacked);
// Limited is deferred until the standard is on disk. A character's bars and
// spaces are a value's place in the ordered list of the width sequences its
// group allows (n modules in four elements, none wider than the group's
// widest, at least one narrow where the group asks): the lists are
// enumerated here, not tabled, so that a group is its few numbers (the
// standard's values are a prefix of each list). The standard's other tables
// — the checksum weights, Expanded's finder sequences and weight rows — are
// data in databar_tables.h.
namespace sgcl::inline v1::codec::detail {
    // The width sequences of a group: n modules in k elements, none past
    // `widest`, at least one of width 1 unless `no_narrow`; lexicographic
    // (the first element's width first), the order of the standard's width
    // algorithm (ISO/IEC 24724 Annex B), whose values are a prefix of it
    struct DataBarList {
        int k;
        std::vector<std::array<uint8_t, 8>> list;

        SGCL_API DataBarList(int n, int elements, int widest, bool no_narrow);

        SGCL_API int rank(const int* w) const noexcept;
    };

    // A group of characters (the standard's Tables 1, 2, 6 and 8): its first
    // value, the size `t` of its minor subset, which subset is major (value
    // = first + major × t + minor), the odd elements' modules, widest and
    // narrow rule, the even ones'
    struct DataBarGroup {
        int first, t;
        bool odd_major;
        int odd_modules, odd_widest;
        bool odd_no_narrow;
        int even_modules, even_widest;
        bool even_no_narrow;
    };

    struct DataBarCharset {
        int k;   // elements of each parity
        int total;
        std::vector<DataBarGroup> groups;
        std::vector<DataBarList> odd, even;

        SGCL_API DataBarCharset(int elements, int values, std::vector<DataBarGroup> g);

        int end_of(size_t g) const noexcept {
            return g + 1 < groups.size() ? groups[g + 1].first : total;
        }

        // A value's odd and even widths (k each); false past the set
        SGCL_API bool widths(int value, int* o, int* e) const noexcept;

        // The value of odd and even widths; -1 for none
        SGCL_API int value(const int* o, const int* e) const noexcept;
    };

    // Omnidirectional's outside characters (16 modules; Table 1) and inside
    // ones (15; Table 2)
    SGCL_API const DataBarCharset& databar_outside();

    SGCL_API const DataBarCharset& databar_inside();

    // Expanded's characters (17 modules; Table 8)
    SGCL_API const DataBarCharset& databar_expanded_chars();

    // Omnidirectional's nine finder patterns (five elements, 15 modules; Table 4)
    inline constexpr uint8_t DataBarFinders[9][5] = {{3, 8, 2, 1, 1}, {3, 5, 5, 1, 1}, {3, 3, 7, 1, 1}, {3, 1, 9, 1, 1}, {2, 7, 4, 1, 1},
                                                     {2, 5, 6, 1, 1}, {2, 3, 8, 1, 1}, {1, 5, 7, 1, 1}, {1, 3, 9, 1, 1}};

    // A character's elements in the symbol's order: odd and even
    // interleaved, odd first (k of each)
    SGCL_INLINE_HOT void databar_interleave(const int* o, const int* e, int k, int* out) noexcept {
        for (int i = 0; i < k; ++i) {
            out[2 * i] = o[i];
            out[2 * i + 1] = e[i];
        }
    }

    // ---- Omnidirectional ---------------------------------------------------

    // The 46 elements of a GTIN's symbol (space first): guard, outside
    // character, left finder, inside reversed, inside, right finder
    // reversed, outside reversed, guard
    SGCL_API bool databar_elements(const std::string& gtin13, std::vector<int>& el);

    // The digits of a GTIN: 13 (the check added), 14 (checked), or "(01)" and 14
    SGCL_API expected<std::string, error> databar_gtin(std::string_view in);

    SGCL_API void databar_row(BarcodeSymbol& s, const std::vector<int>& el, size_t from, size_t to, bool dark_first);

    SGCL_API expected<BarcodeSymbol, error> databar_encode(std::string_view in, const DataBarOptions& o);

    // ---- Expanded: the bit stream ------------------------------------------

    // The finder patterns A..F (five elements), the sequences by the number
    // of pairs (1: A1, 2: A2 reversed, 3: B1 …)
    inline constexpr uint8_t DataBarExpandedFinders[6][5] = {{1, 8, 4, 1, 1}, {3, 6, 4, 1, 1}, {3, 4, 6, 1, 1},
                                                             {3, 2, 8, 1, 1}, {2, 6, 5, 1, 1}, {2, 2, 9, 1, 1}};


    // The weight of element j of a character at weight row r: 3^(8r + j) mod 211
    SGCL_INLINE_HOT int databar_expanded_weight(int row, int j) noexcept {
        int w = 1;
        for (int i = 0; i < 8 * row + j; ++i) {
            w = w * 3 % 211;
        }
        return w;
    }

    class DataBarBits {
    public:
        std::vector<uint8_t> bits;

        void put(uint32_t v, int n) {
            for (int i = n - 1; i >= 0; --i) {
                bits.push_back(uint8_t((v >> i) & 1));
            }
        }
    };

    // General-purpose encodation of element strings (FNC1 as -1): numeric
    // pairs, alphanumeric and ISO 646 with their latches; false for a
    // character outside ISO 646's subset of GS1 (# $ @ and the like)
    SGCL_API bool databar_general(const std::vector<int>& in, DataBarBits& b, bool& numeric_at_end);

    // The bit stream of element strings: method 1 for (01) first (its
    // 13 digits after the indicator as 4 and 4 × 10 bits), else general
    // purpose ("00"); the variable-length field; padding to whole 12-bit
    // characters (at least 4 of them with the check)
    // `refused` tells a character outside the sets from a stream too long
    SGCL_API bool databar_expanded_bits(const std::vector<int>& el, std::vector<unsigned>& words, bool& refused, size_t min_chars = 0);

    // The elements of an Expanded symbol of 12-bit data characters: the
    // check character first, the pairs with their finders, the guards
    SGCL_API bool databar_expanded_elements(const std::vector<unsigned>& data, std::vector<int>& el, std::vector<size_t>& segment_ends);

    // Expanded Stacked (ISO/IEC 24724, the layout held to libzint's in the
    // tests): rows of `segments` characters with their finders, each with
    // its guards; when a row holds an even number of pairs, the even rows
    // (the second, the fourth …) read right to left, but a last one of an odd
    // number of pairs, which reads left to right a module further right;
    // between rows three separator rows, the complements of the rows they
    // touch (their finders' light elements dark and light in turn) round a
    // row of modules dark and light in turn
    SGCL_API void databar_expanded_stack(BarcodeSymbol& s, const std::vector<int>& el, const std::vector<size_t>& ends, uint32_t segments);

    // The symbol of element strings (FNC1 as -1, first): its bit stream,
    // its characters and finders, in one row or in rows of o.segments.
    // What the writer draws and what a reader rebuilds from the bytes it read
    SGCL_API expected<BarcodeSymbol, error> databar_expanded_symbol(const std::vector<int>& elements, const DataBarExpandedOptions& o);

    SGCL_API expected<BarcodeSymbol, error> databar_expanded_encode(std::string_view text, const DataBarExpandedOptions& o);
}
