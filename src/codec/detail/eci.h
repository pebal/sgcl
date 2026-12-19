//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/encoding.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Extended Channel Interpretation (AIM ECI): the designators the 2D
// symbologies write in front of data that is not in their default
// character set, turned into the character set's text as UTF-8; the
// parenthesised text of GS1 element strings. Shared by every reader of
// symbols, and by the writers that write an ECI.
namespace sgcl::inline v1::codec::detail {
    // A run of a symbol's data under one interpretation: its bytes as the
    // symbol carries them and the ECI in force (-1: none, the symbology's
    // default)
    struct ScanPiece {
        std::string bytes;
        int eci = -1;
    };

    SGCL_INLINE_HOT void eci_put(std::string& out, uint32_t c) {
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }

    inline constexpr uint32_t EciReplacement = 0xFFFD;

    // Code page 437's upper half (ECI 0 and 2)
    inline constexpr uint16_t Cp437High[128] = {
        0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
        0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
        0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
        0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
        0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
        0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
        0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
        0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
    };

    // The Kanji table read backwards: a 13-bit value of QR's Kanji mode (a
    // Shift JIS pair of JIS X 0208) to its code point, 0 for none; made at
    // the first use and kept for the process (a table, never freed)
    SGCL_API const std::vector<uint16_t>& qr_kanji_inverse();

    // A QR Kanji value as its Shift JIS pair
    SGCL_INLINE_HOT uint32_t qr_kanji_sjis(uint32_t v) noexcept {
        const uint32_t c = (v / 0xC0) << 8 | (v % 0xC0);
        return c + (c < 0x1F00 ? 0x8140 : 0xC140);
    }

    // Shift JIS (ECI 20): ASCII as WHATWG reads it, the half-width katakana,
    // and the pairs of JIS X 0208 through the Kanji table; what falls
    // outside it (the vendors' extensions, the user area) is U+FFFD
    SGCL_API void eci_shift_jis(std::string_view s, std::string& out);

    // Bytes through one of txt's encodings
    inline void eci_txt(std::string_view s, txt::encoding e, std::string& out) {
        const auto* p = reinterpret_cast<const byte*>(s.data());
        const string t = txt::decode(span<const byte>(p, s.size()), e);
        out.append(t.data(), t.size());
    }

    // The txt encoding of an ECI, or false when txt has none for it
    SGCL_API bool eci_encoding(int eci, txt::encoding& e) noexcept;

    // A piece's bytes as UTF-8 by its ECI. No ECI: UTF-8 when the bytes are
    // valid UTF-8 (what writers that put UTF-8 without an ECI mean), else
    // ISO-8859-1, the default of the symbologies.
    //
    // TODO(r2-g15): Big5 (28), GB2312 (29), GBK (31), GB18030 (32) and
    // EUC-KR (30) go through txt's multibyte decoders once txt has them (add
    // their cases to eci_encoding); until then their ASCII bytes are kept and
    // every other byte is U+FFFD — the Unicode character for "not decoded",
    // never a guess — and data() has the bytes exact. An ECI no list assigns
    // is read the same way.
    SGCL_API void eci_append(const ScanPiece& piece, std::string& out);

    SGCL_API std::string eci_text(const std::vector<ScanPiece>& pieces);

    SGCL_API std::string eci_bytes(const std::vector<ScanPiece>& pieces);

    // ---- GS1 ---------------------------------------------------------------

    // The digits of a GS1 Application Identifier by its first two (the GS1
    // General Specifications' table of AI prefixes), 0 for a prefix no AI has
    SGCL_API int gs1_ai_digits(char a, char b) noexcept;

    // Element strings as a scanner sends them (GS after each of a variable
    // length but the last) in the form the gs1_128 writer takes:
    // "(01)09501101530003(17)140704(10)AB-123"; false when they do not parse
    // as element strings (a value of a byte outside '!'..'~' included), or
    // hold none (the caller keeps the bytes)
    SGCL_API bool gs1_bracketed(std::string_view raw, std::string& out);
}
