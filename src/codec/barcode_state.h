//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/codec/barcode.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/codec/barcode.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstdint>
#include <string>

namespace sgcl::inline v1::codec {
    namespace detail {
        // The symbol, and of a symbol read where it was and its
        // structured append. What grows with the symbol (its modules, its
        // text and data) is managed, so that a dropped symbol counts toward
        // the collector's trigger (RULES 3.2, pitfall 34); a writer builds
        // the plain BarcodeSymbol and the constructor copies it in once, its
        // modules at their exact count (DESIGN 1009). The managed bytes of
        // the largest of each kind, the blocks the size classes give
        // (CodecBarcodeBounds_Tests.ASymbolsManagedBytesGrowWithItsText):
        // Code 128 3328 (2224 modules), Code 39 2360, Code 93 1688, Codabar
        // 1772, ITF 1052; PDF417 of 30 x 90 71 568, Aztec of 151 x 151
        // 41 728, Data Matrix of 144 x 144 30 800
        struct BarcodeState {
            BarcodeKind kind = BarcodeKind::code128;
            uint32_t width = 0, height = 1;
            uint32_t quiet = 10;
            uint32_t bar_height = 0;   // 0 for a 2D symbol
            bool gs1 = false;
            vector<uint8_t> modules;   // a byte a module, row after row
            string text;
            string data;               // the bytes it carries (a symbol made of text: the text, shared)
            std::string add_on;        // plain: an EAN/UPC add-on's 2 or 5 digits
            bool read = false;
            bool has_part = false;
            uint32_t part_index = 0, part_count = 0;
            std::string part_id;   // plain: a structured append's id, a few characters (DESIGN 886)
            double corners[8] = {};
        };
    }
}
