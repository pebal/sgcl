//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/eci.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/txt/encoding.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/eci.h>
#include <src/codec/detail/qr_kanji.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    const std::vector<uint16_t>& qr_kanji_inverse() {
        static const std::vector<uint16_t> table = [] {
            std::vector<uint16_t> t(8192, 0);
            for (const QrKanji& k : QrKanjiTable) {
                t[k.value] = k.code_point;
            }
            return t;
        }();
        return table;
    }

    void eci_shift_jis(std::string_view s, std::string& out) {
        const auto& inverse = qr_kanji_inverse();
        for (size_t i = 0; i < s.size(); ++i) {
            const uint32_t b = uint8_t(s[i]);
            if (b < 0x80) {
                out += char(b);
                continue;
            }
            if (b >= 0xA1 && b <= 0xDF) {
                eci_put(out, 0xFF61 + (b - 0xA1));
                continue;
            }
            if (((b >= 0x81 && b <= 0x9F) || (b >= 0xE0 && b <= 0xFC)) && i + 1 < s.size()) {
                const uint32_t t = uint8_t(s[i + 1]);
                if (t >= 0x40 && t <= 0xFC && t != 0x7F) {
                    ++i;
                    const uint32_t c = b << 8 | t;
                    uint32_t cp = 0;
                    if ((c >= 0x8140 && c <= 0x9FFC) || (c >= 0xE040 && c <= 0xEBBF)) {
                        const uint32_t d = c - (c <= 0x9FFC ? 0x8140 : 0xC140);
                        const uint32_t v = (d >> 8) * 0xC0 + (d & 0xFF);
                        cp = v < inverse.size() ? inverse[v] : 0;
                    }
                    eci_put(out, cp ? cp : EciReplacement);
                    continue;
                }
            }
            eci_put(out, EciReplacement);
        }
    }

    bool eci_encoding(int eci, txt::encoding& e) noexcept {
        using txt::encoding;
        switch (eci) {
            case 1: case 3: case 899: e = encoding::latin1; return true;   // 899: binary, shown byte for byte
            case 4: e = encoding::iso8859_2; return true;
            case 5: e = encoding::iso8859_3; return true;
            case 6: e = encoding::iso8859_4; return true;
            case 7: e = encoding::iso8859_5; return true;
            case 8: e = encoding::iso8859_6; return true;
            case 9: e = encoding::iso8859_7; return true;
            case 10: e = encoding::iso8859_8; return true;
            case 11: e = encoding::windows1254; return true;   // ISO-8859-9: windows-1254 is its superset (WHATWG reads it so)
            case 12: e = encoding::iso8859_10; return true;
            case 13: e = encoding::windows874; return true;    // ISO-8859-11: windows-874 its superset, as WHATWG
            case 15: e = encoding::iso8859_13; return true;
            case 16: e = encoding::iso8859_14; return true;
            case 17: e = encoding::iso8859_15; return true;
            case 18: e = encoding::iso8859_16; return true;
            case 21: e = encoding::windows1250; return true;
            case 22: e = encoding::windows1251; return true;
            case 23: e = encoding::windows1252; return true;
            case 24: e = encoding::windows1256; return true;
            case 25: e = encoding::utf16be; return true;
            case 26: e = encoding::utf8; return true;
            case 27: case 170: e = encoding::ascii; return true;
            case 33: e = encoding::utf16le; return true;
            case 34: e = encoding::utf32be; return true;
            case 35: e = encoding::utf32le; return true;
            default: return false;
        }
    }

    void eci_append(const ScanPiece& piece, std::string& out) {
        const std::string_view s = piece.bytes;
        if (piece.eci < 0) {
            bool ascii = true;
            for (char c : s) {
                ascii &= uint8_t(c) < 0x80;
            }
            if (ascii) {
                out += s;
                return;
            }
            const string as(s.data(), s.size());
            eci_txt(s, as.is_valid_utf8() ? txt::encoding::utf8 : txt::encoding::latin1, out);
            return;
        }
        if (piece.eci == 0 || piece.eci == 2) {
            for (char c : s) {
                const uint8_t b = uint8_t(c);
                eci_put(out, b < 0x80 ? b : Cp437High[b - 0x80]);
            }
            return;
        }
        if (piece.eci == 20) {
            eci_shift_jis(s, out);
            return;
        }
        txt::encoding e;
        if (eci_encoding(piece.eci, e)) {
            eci_txt(s, e, out);
            return;
        }
        for (char c : s) {
            const uint8_t b = uint8_t(c);
            eci_put(out, b < 0x80 ? b : EciReplacement);
        }
    }

    std::string eci_text(const std::vector<ScanPiece>& pieces) {
        std::string out;
        for (const auto& p : pieces) {
            eci_append(p, out);
        }
        return out;
    }

    std::string eci_bytes(const std::vector<ScanPiece>& pieces) {
        std::string out;
        for (const auto& p : pieces) {
            out += p.bytes;
        }
        return out;
    }

    int gs1_ai_digits(char a, char b) noexcept {
        const int p = (a - '0') * 10 + (b - '0');
        if (p < 0 || p > 99) {
            return 0;
        }
        if (p <= 22 || p == 30 || p == 37 || p >= 90) {
            return 2;
        }
        if ((p >= 23 && p <= 29) || (p >= 40 && p <= 42) || p == 71) {
            return 3;
        }
        if ((p >= 31 && p <= 36) || (p >= 38 && p <= 39) || p == 43 || p == 70 || (p >= 72 && p <= 89)) {
            return 4;
        }
        return 3;
    }

    bool gs1_bracketed(std::string_view raw, std::string& out) {
        out.clear();
        size_t i = 0;
        if (raw.empty()) {
            return false;
        }
        while (i < raw.size()) {
            if (raw[i] == '\x1D') {
                ++i;
                continue;
            }
            if (i + 2 > raw.size() || raw[i] < '0' || raw[i] > '9' || raw[i + 1] < '0' || raw[i + 1] > '9') {
                return false;
            }
            const int n = gs1_ai_digits(raw[i], raw[i + 1]);
            if (n == 0 || i + size_t(n) > raw.size()) {
                return false;
            }
            const std::string ai(raw.substr(i, size_t(n)));
            for (char c : ai) {
                if (c < '0' || c > '9') {
                    return false;
                }
            }
            const int fixed = gs1_predefined_length(ai);
            size_t end;
            if (fixed) {
                end = i + size_t(fixed);
                if (end > raw.size()) {
                    return false;
                }
            } else {
                end = raw.find('\x1D', i + size_t(n));
                if (end == std::string_view::npos) {
                    end = raw.size();
                }
            }
            if (end <= i + size_t(n)) {
                return false;
            }
            // a value is of GS1's printable ASCII: other bytes (a control
            // character, a byte past 0x7F) are no element string, and the
            // caller keeps the bytes as text of their own
            for (size_t k = i + size_t(n); k < end; ++k) {
                if (raw[k] < '!' || raw[k] > '~') {
                    return false;
                }
            }
            out += '(';
            out += ai;
            out += ')';
            out += raw.substr(i + size_t(n), end - i - size_t(n));
            i = end;
        }
        return !out.empty();   // GS alone: no element string
    }
}
