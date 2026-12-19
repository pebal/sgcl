//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/qr.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vector>

// QR code generation, ISO/IEC 18004:2015 (Model 2): the data cut into
// segments of the four modes, the bit stream, Reed-Solomon over GF(256)
// in blocks interleaved, the symbol's function patterns, the data placed
// in its zigzag, the eight masks scored by the four penalty rules, the
// format and version information with their BCH codes.
namespace sgcl::inline v1::codec::detail {
    enum class QrMode : uint8_t { numeric, alphanumeric, byte, kanji, eci };

    // A segment: its mode, how many characters (bytes for byte mode) and
    // its data bits
    struct QrSegment {
        QrMode mode;
        uint32_t count;
        std::vector<bool> bits;
    };

    struct QrTables {
        // The error correction codewords of a block, and the number of
        // blocks, by level (L, M, Q, H) and version (ISO/IEC 18004 table 9)
        static constexpr int8_t ecc_per_block[4][41] = {
            {-1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
             28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
            {-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
             26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
            {-1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30,
             28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
            {-1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28,
             30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
        };
        static constexpr int8_t blocks[4][41] = {
            {-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8,
             8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
            {-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
             17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
            {-1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20,
             23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
            {-1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25,
             25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81},
        };
    };

    // The modules of a version that hold data and error correction: the
    // whole square less the function patterns (6.4.10)
    SGCL_INLINE_HOT constexpr int qr_raw_modules(int v) noexcept {
        int n = (16 * v + 128) * v + 64;
        if (v >= 2) {
            const int align = v / 7 + 2;
            n -= (25 * align - 10) * align - 55;
            if (v >= 7) {
                n -= 36;
            }
        }
        return n;
    }

    // The data codewords of a version at a level
    SGCL_INLINE_HOT constexpr int qr_data_codewords(int v, QrLevel l) noexcept {
        return qr_raw_modules(v) / 8 - QrTables::ecc_per_block[int(l)][v] * QrTables::blocks[int(l)][v];
    }

    // The bits of a segment's character count, by mode and version group
    SGCL_INLINE_HOT constexpr int qr_count_bits(QrMode m, int v) noexcept {
        const int g = v <= 9 ? 0 : v <= 26 ? 1 : 2;
        switch (m) {
            case QrMode::numeric: return 10 + 2 * g;
            case QrMode::alphanumeric: return 9 + 2 * g;
            case QrMode::byte: return g == 0 ? 8 : 16;
            case QrMode::kanji: return 8 + 2 * g;
            default: return 0;
        }
    }

    // The value of a character in alphanumeric mode, -1 for one it lacks
    SGCL_INLINE_HOT constexpr int qr_alnum(uint32_t c) noexcept {
        if (c >= '0' && c <= '9') {
            return int(c - '0');
        }
        if (c >= 'A' && c <= 'Z') {
            return int(c - 'A' + 10);
        }
        switch (c) {
            case ' ': return 36;
            case '$': return 37;
            case '%': return 38;
            case '*': return 39;
            case '+': return 40;
            case '-': return 41;
            case '.': return 42;
            case '/': return 43;
            case ':': return 44;
            default: return -1;
        }
    }

    // The 13-bit value of a character in Kanji mode, -1 for one it lacks
    SGCL_API int qr_kanji(uint32_t c) noexcept;

    SGCL_INLINE_HOT void qr_append(std::vector<bool>& bits, uint32_t value, int n) {
        for (int i = n - 1; i >= 0; --i) {
            bits.push_back(((value >> i) & 1) != 0);
        }
    }

    // A character of the text: its code point and the bytes it takes
    struct QrChar {
        uint32_t code_point;
        uint32_t at;       // its first byte in the text
        uint8_t length;    // its bytes in UTF-8 (or 1, for text that is not UTF-8)
    };

    // The segments of a text for versions of one group, the fewest bits:
    // a dynamic programme over the characters, the cost of each mode's
    // characters in sixths of a bit (numeric 10/3 bits, alphanumeric 11/2,
    // byte 8 a byte, Kanji 13), a segment's header (4 bits and its count)
    // where a mode starts, a numeric or alphanumeric segment's fraction
    // rounded up where it ends
    SGCL_API std::vector<QrSegment> qr_segments(const std::string_view& text, const std::vector<QrChar>& chars, int version, bool kanji);

    // The bits segments take at a version: their headers and data; -1 for
    // a count past what its field holds
    SGCL_API long long qr_bits_of(const std::vector<QrSegment>& segs, int version) noexcept;

    // ------------------------------------------------------------------
    // Reed-Solomon over GF(2^8), the polynomial x^8 + x^4 + x^3 + x^2 + 1

    // Powers of the generator 2 and their logarithms
    struct QrGf {
        uint8_t exp[512] = {};
        uint8_t log[256] = {};

        constexpr QrGf() noexcept {
            uint32_t v = 1;
            for (int i = 0; i < 255; ++i) {
                exp[i] = uint8_t(v);
                log[v] = uint8_t(i);
                v <<= 1;
                if (v & 0x100) {
                    v ^= 0x11D;
                }
            }
            for (int i = 255; i < 512; ++i) {
                exp[i] = exp[i - 255];
            }
        }
    };

    inline constexpr QrGf QrGfTables{};

    SGCL_INLINE_HOT uint8_t qr_gf_mul(uint8_t a, uint8_t b) noexcept {
        if (a == 0 || b == 0) {
            return 0;
        }
        return QrGfTables.exp[QrGfTables.log[a] + QrGfTables.log[b]];
    }

    // The generator polynomial of degree n, its coefficients from the
    // highest power down, the leading 1 left out
    SGCL_API std::vector<uint8_t> qr_rs_generator(int n);

    SGCL_API void qr_rs_remainder(const uint8_t* data, size_t n, const std::vector<uint8_t>& g, uint8_t* out) noexcept;

    // ------------------------------------------------------------------
    // The symbol

    class QrSymbol {
    public:
        int version = 1;
        QrLevel level = QrLevel::medium;
        int mask = 0;
        int size = 21;
        bool micro = false;          // a Micro QR symbol (qr_micro.h builds it)
        std::vector<uint8_t> dark;   // size × size, row by row

        // The symbol of the data codewords (padded to the version's
        // capacity) at a version and level, the mask given or chosen (-1)
        SGCL_API void build(const std::vector<uint8_t>& data, int v, QrLevel l, int forced_mask);

        // The four penalty rules of 7.8.3 over the masked symbol: N1 runs of
        // five or more modules of one color in a row or a column, 3 and 1
        // for each module past five; N2 blocks of 2 x 2 of one color, 3
        // each; N3 the finder's 1:1:3:1:1 with four light modules of the
        // symbol on either side (the quiet zone not counted, as the
        // standard draws the pattern and as CoreImage's generator scores
        // it), 40 each; N4
        // the share of dark modules, 10 for every 5 % away from half
        SGCL_API long penalty() const;

        SGCL_INLINE_HOT int at(int x, int y) const noexcept {
            return dark[size_t(y) * size + size_t(x)];
        }

        // The bytes its blocks hold: the modules, the function patterns'
        // map and the data modules' order (DESIGN 1417)
        size_t held_bytes() const noexcept {
            return dark.capacity() + _function.capacity() + _data.capacity() * sizeof(uint32_t);
        }

        // ---- what reading shares with writing ----

        // The function patterns of version v laid out (dark holds them),
        // before any data: the map reading samples against
        SGCL_API void layout(int v);

        // Whether the module at column x, row y is a function pattern's
        // (layout or build first)
        SGCL_INLINE_HOT bool function_module(int x, int y) const noexcept {
            return _function[size_t(y) * size + size_t(x)] != 0;
        }

        // The modules of the data's bits in the order _place fills them
        // (y * size + x each), the remainder bits included
        SGCL_API std::vector<uint32_t> data_positions() const;

        // Whether mask m flips the module at column x, row y
        static constexpr bool flips(int m, int x, int y) noexcept {
            return _flips(m, x, y);
        }

        // The centres of the alignment patterns on one axis
        std::vector<int> alignment_positions() const {
            return _alignment_positions();
        }

    private:
        std::vector<uint8_t> _function;
        std::vector<uint32_t> _data;   // the data modules: index << 7 | (y mod 12) << 3 | x mod 6

        SGCL_INLINE_HOT void _set(int x, int y, bool d) noexcept {
            dark[size_t(y) * size + size_t(x)] = d ? 1 : 0;
            _function[size_t(y) * size + size_t(x)] = 1;
        }

        SGCL_API void _finder(int cx, int cy) noexcept;

        SGCL_API void _alignment(int cx, int cy) noexcept;

        // The centres of the alignment patterns on one axis (annex E)
        SGCL_API std::vector<int> _alignment_positions() const;

        SGCL_API void _function_patterns();

        // The format information: the level's two bits and the mask's
        // three, BCH (15, 5), XOR 101010000010010 (7.9)
        SGCL_API void _format(int m) noexcept;

        // The version information of versions 7 and up: BCH (18, 6) (7.10)
        SGCL_API void _version() noexcept;

        // The data codewords cut into blocks, each with its error
        // correction, interleaved (7.6)
        SGCL_API std::vector<uint8_t> _interleaved(const std::vector<uint8_t>& data) const;

        // The codewords into the modules that are not function patterns:
        // pairs of columns from the right, upward then downward, column 6
        // skipped (7.7.3); the remainder bits light
        SGCL_API void _place(const std::vector<uint8_t>& codewords) noexcept;

        // Whether mask m flips the module at column x, row y (7.8.2)
        static constexpr bool _flips(int m, int x, int y) noexcept {
            switch (m) {
                case 0: return (x + y) % 2 == 0;
                case 1: return y % 2 == 0;
                case 2: return x % 3 == 0;
                case 3: return (x + y) % 3 == 0;
                case 4: return (x / 3 + y / 2) % 2 == 0;
                case 5: return x * y % 2 + x * y % 3 == 0;
                case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
                default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
            }
        }

        // The eight patterns over their period: row y mod 12, column x mod 6
        struct MaskTable {
            uint8_t flips[8][12 * 8] = {};

            constexpr MaskTable() noexcept {
                for (int m = 0; m < 8; ++m) {
                    for (int y = 0; y < 12; ++y) {
                        for (int x = 0; x < 6; ++x) {
                            flips[m][y << 3 | x] = _flips(m, x, y) ? 1 : 0;
                        }
                    }
                }
            }
        };

        // The mask's pattern XORed into the data modules
        SGCL_API void _apply_mask(int m) noexcept;
    };
}
