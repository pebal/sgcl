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
#include <string_view>
#include <vector>

// More linear symbologies: Code 39 with its full ASCII and the mod 43 check
// (ISO/IEC 16388), Code 93 with its shift characters and checks C and K
// (AIM USS-93), Codabar (EN 798), and the 2- and 5-digit add-ons of EAN-13,
// UPC-A and UPC-E (ISO/IEC 15420). Each character's bars and spaces from
// the symbology's table; wide elements three modules.
namespace sgcl::inline v1::codec::detail {
    // ---- Code 39 -----------------------------------------------------------

    // The 43 characters in the order of their check values, and '*'
    inline constexpr char Code39Chars[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-. $/+%";

    // Each character's nine elements, bar first, a bit set for a wide one
    // (the first element the highest bit)
    inline constexpr uint16_t Code39Wide[44] = {
        0x034, 0x121, 0x061, 0x160, 0x031, 0x130, 0x070, 0x025, 0x124, 0x064, 0x109, 0x049, 0x148, 0x019, 0x118,
        0x058, 0x00D, 0x10C, 0x04C, 0x01C, 0x103, 0x043, 0x142, 0x013, 0x112, 0x052, 0x007, 0x106, 0x046, 0x016,
        0x181, 0x0C1, 0x1C0, 0x091, 0x190, 0x0D0, 0x085, 0x184, 0x0C4, 0x0A8, 0x0A2, 0x08A, 0x02A, 0x094,   // the last '*'
    };

    SGCL_INLINE_HOT int code39_value(char c) noexcept {
        for (int i = 0; i < 43; ++i) {
            if (Code39Chars[i] == c) {
                return i;
            }
        }
        return -1;
    }

    // Full ASCII: each of 0..127 as one character or a shift pair
    SGCL_API std::string code39_full_ascii(unsigned char c);

    // A shift pair back to its character, -1 for a pair full ASCII has none of
    SGCL_API int code39_pair(char shift, char c) noexcept;

    SGCL_INLINE_HOT void code39_char(BarcodeSymbol& s, int value) {
        const uint16_t p = Code39Wide[value];
        for (int i = 8; i >= 0; --i) {
            const bool wide = (p >> i) & 1;
            s.modules.insert(s.modules.end(), wide ? 3 : 1, uint8_t((8 - i) % 2 == 0));
        }
    }

    SGCL_API expected<BarcodeSymbol, error> code39_encode(std::string_view text, const Code39Options& o);

    // ---- Code 93 -----------------------------------------------------------

    // The 47 characters' nine modules (a bit set for a bar, the first the
    // highest), and the start/stop: 0..9, A..Z, - . space $ / + %, then the
    // shifts ($) (%) (/) (+), then '*'
    inline constexpr uint16_t Code93Modules[48] = {
        0x114, 0x148, 0x144, 0x142, 0x128, 0x124, 0x122, 0x150, 0x112, 0x10A, 0x1A8, 0x1A4, 0x1A2, 0x194, 0x192, 0x18A,
        0x168, 0x164, 0x162, 0x134, 0x11A, 0x158, 0x14C, 0x146, 0x12C, 0x116, 0x1B4, 0x1B2, 0x1AC, 0x1A6, 0x196, 0x19A,
        0x16C, 0x166, 0x136, 0x13A, 0x12E, 0x1D4, 0x1D2, 0x1CA, 0x16E, 0x176, 0x1AE, 0x126, 0x1DA, 0x1D6, 0x132, 0x15E,
    };

    inline constexpr int Code93Dollar = 43, Code93Percent = 44, Code93Slash = 45, Code93Plus = 46, Code93Star = 47;

    // A character's values: one of the 43, or a shift and a letter
    SGCL_API void code93_values(unsigned char c, std::vector<int>& out);

    SGCL_INLINE_HOT void code93_char(BarcodeSymbol& s, int value) {
        const uint16_t p = Code93Modules[value];
        for (int i = 8; i >= 0; --i) {
            s.modules.push_back(uint8_t((p >> i) & 1));
        }
    }

    // The check of values by weights 1..max from the right, mod 47 (max > 0;
    // any length)
    SGCL_API int code93_check(const std::vector<int>& v, int max) noexcept;

    SGCL_API expected<BarcodeSymbol, error> code93_encode(std::string_view text);

    // ---- Codabar -----------------------------------------------------------

    inline constexpr char CodabarChars[] = "0123456789-$:/.+ABCD";

    // Each character's seven elements, bar first, a bit set for a wide one
    inline constexpr uint8_t CodabarWide[20] = {0x03, 0x06, 0x09, 0x60, 0x12, 0x42, 0x21, 0x24, 0x30, 0x48,
                                                0x0C, 0x18, 0x45, 0x51, 0x54, 0x15, 0x1A, 0x29, 0x0B, 0x0E};

    SGCL_INLINE_HOT int codabar_value(char c) noexcept {
        for (int i = 0; i < 20; ++i) {
            if (CodabarChars[i] == c) {
                return i;
            }
        }
        return -1;
    }

    SGCL_API expected<BarcodeSymbol, error> codabar_encode(std::string_view text);

    // ---- EAN add-ons -------------------------------------------------------

    inline constexpr const char* Ean5Parity[10] = {"GGLLL", "GLGLL", "GLLGL", "GLLLG", "LGGLL", "LLGGL", "LLLGG", "LGLGL", "LGLLG", "LLGLG"};

    SGCL_INLINE_HOT int ean5_checksum(const std::string& d) noexcept {
        return (3 * ((d[0] - '0') + (d[2] - '0') + (d[4] - '0')) + 9 * ((d[1] - '0') + (d[3] - '0'))) % 10;
    }

    // An add-on's parities: EAN-2 by its value mod 4, EAN-5 by its checksum
    SGCL_API std::string ean_add_on_parity(const std::string& d);

    // The add-on after a symbol: a gap of 9 modules, the guard 1011, the
    // digits separated by 01
    SGCL_API expected<void, error> ean_add_on(BarcodeSymbol& s, std::string_view add_on);
}
