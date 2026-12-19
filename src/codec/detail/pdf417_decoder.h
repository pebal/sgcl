//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_geometry.h>
#include <src/codec/detail/scan_image.h>
#include <src/codec/detail/scan_lines.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

// PDF417 reading (ISO/IEC 15438): the start and stop patterns found on lines
// across the symbol, the lines of one symbol grouped by its left edge, then
// read densely, a line a module apart; each line's codewords by their 17
// modules matched in the writer's three clusters, the row told by the left
// row indicator; the codewords voted for across lines, those no line read
// erasures, Reed–Solomon over GF(929), then the compactions (text with its
// sub-modes, bytes, numbers), ECI and the Macro PDF417 control block.
namespace sgcl::inline v1::codec::detail {
    // The writer's patterns read backwards: a cluster's 16 low bits of the
    // pattern to its value, sorted
    struct Pdf417Inverse {
        std::vector<std::pair<uint16_t, uint16_t>> by[3];

        SGCL_API Pdf417Inverse();

        int find(int cluster, uint16_t key) const noexcept {
            const auto& t = by[cluster];
            auto it = std::lower_bound(t.begin(), t.end(), std::pair<uint16_t, uint16_t>(key, 0));
            return it != t.end() && it->first == key ? int(it->second) : -1;
        }
    };

    inline const Pdf417Inverse& pdf417_inverse() {
        static const Pdf417Inverse t;
        return t;
    }

    // A codeword of eight elements (bar first): its cluster (0, 1, 2) and
    // value, or false
    SGCL_API bool pdf417_codeword(const float* w, int& cluster, int& value);

    // What one line across a symbol read: its row and the codewords
    struct Pdf417Line {
        int row = -1;
        int left = -1, right = -1;            // the row indicators' values
        std::vector<int> words;               // -1 where unread
        bool stop = false;
        ScanPoint from, to;
        double module = 0;
    };

    // A line of elements from a start pattern at dark element i
    SGCL_API bool pdf417_line(const ScanElements& e, size_t i, Pdf417Line& out);

    // The base-900 digits of a numeric group as decimal, the leading 1 left out
    SGCL_API bool pdf417_numeric(const std::vector<unsigned>& group, std::string& out);

    // The data codewords (after the length descriptor) into `found`
    SGCL_API bool pdf417_parse(const std::vector<unsigned>& cw, ScanFound& found);

    // The symbol of the lines read across one symbol
    SGCL_API bool pdf417_assemble(const std::vector<Pdf417Line>& lines, BarcodeRead& out, bool& located);

    // The PDF417 symbols of one pass
    SGCL_API void pdf417_scan(const ScanPass& pass, bool fast, size_t want, std::vector<BarcodeRead>& results, ScanStatus& status);
}
