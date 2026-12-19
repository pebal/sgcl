//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/codec/detail/databar.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// GS1 DataBar reading along lines: the finder patterns found by their five
// elements, the characters beside them rounded to their modules and looked
// up in their groups' ordered width lists; Omnidirectional's left and right
// pairs joined (on one line, or across a stacked symbol's rows) by the
// checksum their finders carry; Expanded's pairs in the order of a finder
// sequence, its check character, then its bit stream: the compressed
// methods and the general-purpose fields of numbers, letters and ISO 646.
namespace sgcl::inline v1::codec::detail {
    // n elements rounded to `modules` (each 1..max), the furthest from their
    // rounding moved first
    SGCL_API bool databar_round(const float* w, int n, int modules, int max, int* out) noexcept;

    // A character of 2k elements (odd first) in a set: its value, its widths
    SGCL_API int databar_char(const float* w, int modules, const DataBarCharset& set, int* x) noexcept;

    // A finder of five elements (15 modules) of a list, forward or reversed: its index, or -1
    template<size_t N>
    inline int databar_finder(const float* w, const uint8_t (&finders)[N][5], bool reversed) noexcept {
        int x[5];
        float r[5];
        for (int i = 0; i < 5; ++i) {
            r[i] = w[reversed ? 4 - i : i];
        }
        if (!databar_round(r, 5, 15, 11, x)) {
            return -1;
        }
        for (size_t f = 0; f < N; ++f) {
            bool same = true;
            for (int i = 0; i < 5; ++i) {
                same &= x[i] == finders[f][i];
            }
            if (same) {
                return int(f);
            }
        }
        return -1;
    }

    // ---- Omnidirectional ---------------------------------------------------

    struct DataBarHalf {
        bool left = true;
        int finder = 0;
        long value = 0;      // 1597 × outside + inside
        int checksum = 0;
        ScanPoint from, to;
        int line = 0;
        double module = 0;
    };

    SGCL_API void databar_halves(const ScanElements& e, int line, std::vector<DataBarHalf>& out);

    // Left and right halves whose checksums agree with their finders: those
    // of one line first (Omnidirectional and Truncated), then those of two
    // rows (Stacked), whose right half lies off the line of its left one; a
    // half joined once. Each pairing charged to the budget
    SGCL_API void databar_join(const std::vector<DataBarHalf>& halves, std::vector<BarcodeRead>& results, double scale, ScanBudget& budget);

    // ---- Expanded: the bit stream ------------------------------------------

    class DataBarReader {
    public:
        explicit DataBarReader(const std::vector<uint8_t>& bits) noexcept
        : _bits(bits) {
        }

        size_t left() const noexcept {
            return _bits.size() - _at;
        }

        SGCL_API bool read(int n, uint32_t& v) noexcept;

        // The next n bits without taking them (0 past the end)
        SGCL_API uint32_t peek(int n) const noexcept;

        void skip(int n) noexcept {
            _at = std::min(_bits.size(), _at + size_t(n));
        }

    private:
        const std::vector<uint8_t>& _bits;
        size_t _at = 0;
    };

    // The general-purpose fields: numbers in pairs, letters, ISO 646, FNC1 as GS
    SGCL_API bool databar_general_decode(DataBarReader& r, std::string& out);

    // 40 bits of a GTIN's twelve digits (with the indicator given): "01" and its 14 digits
    SGCL_API bool databar_gtin_bits(DataBarReader& r, char indicator, std::string& out, bool with_indicator_bits);

    inline std::string databar_pad(uint32_t v, int digits) {
        std::string s = std::to_string(v);
        return s.size() < size_t(digits) ? std::string(size_t(digits) - s.size(), '0') + s : s;
    }

    // The element strings of an Expanded symbol's bits, as a scanner sends them
    SGCL_API bool databar_expanded_decode(const std::vector<uint8_t>& bits, std::string& out);

    // ---- Expanded: the characters ------------------------------------------

    struct DataBarPair {
        int finder = 0;          // 1..12: A1, A2, B1 … (2 a finder reversed)
        int left = -1, right = -1;
        int lw[8] = {}, rw[8] = {};
        ScanPoint from, to;
        double module = 0;
    };

    SGCL_API std::vector<DataBarPair> databar_pairs(const ScanElements& e);

    // Pairs in order as a symbol: the sequence of finders one of the table's,
    // the check character right, the bits decoded
    SGCL_API bool databar_expanded_assemble(const std::vector<DataBarPair>& pairs, std::string& raw);

    // The elements of what an Expanded symbol read carries (as a scanner
    // sends it: GS between element strings), for its writer: FNC1 first,
    // GS as FNC1. Rebuilt from the bytes, not from the text, whose
    // parentheses GS1 data may hold
    SGCL_API std::vector<int> databar_elements_of(const std::string& raw);

    // An Expanded symbol read: rebuilt by the writer from its bytes
    SGCL_API bool databar_expanded_read(const std::string& raw, ScanPoint c0, ScanPoint c1, ScanPoint c2, ScanPoint c3, double scale,
                                      std::vector<BarcodeRead>& results, ScanBudget& budget);

    // The DataBar symbols of one pass's lines
    SGCL_API void databar_scan(const ScanPass& pass, LinearKinds kinds, bool fast, std::vector<BarcodeRead>& results);
}
