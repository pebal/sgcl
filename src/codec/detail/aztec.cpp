//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/aztec.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/aztec.h>
#include <src/codec/detail/barcode_linear.h>
#include <src/codec/detail/gf_rs.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    namespace aztec {
        int code(int mode, unsigned c) noexcept {
            switch (mode) {
                case Upper:
                    return c == ' ' ? 1 : (c >= 'A' && c <= 'Z') ? int(c - 'A') + 2 : -1;
                case Lower:
                    return c == ' ' ? 1 : (c >= 'a' && c <= 'z') ? int(c - 'a') + 2 : -1;
                case Mixed: {
                    if (c == ' ') {
                        return 1;
                    }
                    if (c >= 1 && c <= 13) {
                        return int(c) + 1;   // ^A..^M: 2..14
                    }
                    if (c >= 27 && c <= 31) {
                        return int(c) - 12;   // ESC..US: 15..19
                    }
                    static constexpr char More[] = "@\\^_`|~";
                    for (int i = 0; More[i]; ++i) {
                        if (unsigned(uint8_t(More[i])) == c) {
                            return 20 + i;
                        }
                    }
                    return c == 127 ? 27 : -1;
                }
                case Punct: {
                    if (c == '\r') {
                        return 1;
                    }
                    static constexpr char Chars[] = "!\"#$%&'()*+,-./:;<=>?[]{}";
                    for (int i = 0; Chars[i]; ++i) {
                        if (unsigned(uint8_t(Chars[i])) == c) {
                            return 6 + i;
                        }
                    }
                    return -1;
                }
                default:
                    return c == ' ' ? 1 : (c >= '0' && c <= '9') ? int(c - '0') + 2 : c == ',' ? 12 : c == '.' ? 13 : -1;
            }
        }

        void latch(Bits& b, int& mode, int to) {
            auto in = [&](int m, unsigned c) { b.put(c, bits_of(m)); };
            while (mode != to) {
                switch (mode) {
                    case Upper:
                        if (to == Lower) { in(Upper, 28); mode = Lower; }
                        else if (to == Digit) { in(Upper, 30); mode = Digit; }
                        else { in(Upper, 29); mode = Mixed; }   // Mixed, or on to Punct
                        break;
                    case Lower:
                        if (to == Mixed || to == Punct) { in(Lower, 29); mode = Mixed; }
                        else { in(Lower, 30); mode = Digit; }   // Digit, or on to Upper
                        break;
                    case Mixed:
                        if (to == Lower) { in(Mixed, 28); mode = Lower; }
                        else if (to == Punct) { in(Mixed, 30); mode = Punct; }
                        else { in(Mixed, 29); mode = Upper; }
                        break;
                    case Punct:
                        in(Punct, 31);
                        mode = Upper;
                        break;
                    default:   // Digit
                        in(Digit, 14);
                        mode = Upper;
                        break;
                }
            }
        }

        int home(unsigned c) noexcept {
            if (c >= 'A' && c <= 'Z') {
                return Upper;
            }
            if (c >= 'a' && c <= 'z') {
                return Lower;
            }
            if ((c >= '0' && c <= '9') || c == ',' || c == '.') {
                return code(Punct, c) >= 0 && !(c >= '0' && c <= '9') ? Punct : Digit;
            }
            if (code(Mixed, c) >= 0) {
                return Mixed;
            }
            if (code(Punct, c) >= 0) {
                return Punct;
            }
            return -1;
        }

        std::vector<uint8_t> high_level(const std::vector<uint8_t>& data) {
            Bits b;
            int mode = Upper;
            const size_t n = data.size();
            for (size_t i = 0; i < n;) {
                const unsigned c = data[i];
                if (const int k = code(mode, c); k >= 0) {
                    b.put(unsigned(k), bits_of(mode));
                    ++i;
                    continue;
                }
                if (!held(c)) {
                    // a binary shift: the bytes no mode holds, and those after
                    // them while they too are not held
                    if (mode == Punct || mode == Digit) {
                        latch(b, mode, Upper);
                    }
                    size_t end = i;
                    while (end < n && !held(data[end]) && end - i < 2047 + 31) {
                        ++end;
                    }
                    const size_t len = end - i;
                    b.put(31, 5);   // B/S
                    if (len <= 31) {
                        b.put(unsigned(len), 5);
                    } else {
                        b.put(0, 5);
                        b.put(unsigned(len - 31), 11);
                    }
                    for (size_t k = i; k < end; ++k) {
                        b.put(data[k], 8);
                    }
                    i = end;
                    continue;
                }
                const int to = home(c);
                const bool next_same = i + 1 < n && home(data[i + 1]) == to && code(mode, data[i + 1]) < 0;
                if (to == Punct && !next_same && mode != Punct) {
                    b.put(0, bits_of(mode));   // P/S: one punctuation
                    b.put(unsigned(code(Punct, c)), 5);
                    ++i;
                    continue;
                }
                if (to == Upper && !next_same && (mode == Lower || mode == Digit)) {
                    b.put(mode == Lower ? 28 : 15, bits_of(mode));   // U/S
                    b.put(unsigned(code(Upper, c)), 5);
                    ++i;
                    continue;
                }
                latch(b, mode, to);
                b.put(unsigned(code(mode, c)), bits_of(mode));
                ++i;
            }
            return std::move(b.bits);
        }

        std::vector<unsigned> stuff(const std::vector<uint8_t>& bits, int size) {
            std::vector<unsigned> words;
            const unsigned top_ones = (1u << (size - 1)) - 1;
            for (size_t i = 0; i < bits.size();) {
                unsigned w = 0;
                for (int j = 0; j < size; ++j) {
                    w = w << 1 | (i + size_t(j) < bits.size() ? bits[i + size_t(j)] : 1u);
                }
                const unsigned top = w >> 1;
                if (top == top_ones) {
                    words.push_back(top << 1);
                    i += size_t(size) - 1;
                } else if (top == 0) {
                    words.push_back(1);
                    i += size_t(size) - 1;
                } else {
                    words.push_back(w);
                    i += size_t(size);
                }
            }
            return words;
        }
    }

    std::vector<uint32_t> aztec_bit_positions(int layers, bool compact) {
        const int base = compact ? 11 + 4 * layers : 14 + 4 * layers;
        const int side = aztec_side(layers, compact);
        std::vector<int> at(static_cast<size_t>(base));   // a base coordinate's place in the matrix
        if (compact) {
            for (int i = 0; i < base; ++i) {
                at[size_t(i)] = i;
            }
        } else {
            const int centre = side / 2, half = base / 2;
            for (int i = 0; i < half; ++i) {
                const int off = i + i / 15;
                at[size_t(half - i - 1)] = centre - off - 1;
                at[size_t(half + i)] = centre + off + 1;
            }
        }
        std::vector<uint32_t> out(aztec::capacity_bits(layers, compact));
        // the layers, the outermost first: each its four sides, two modules
        // across (the outer first), from the top left counterclockwise
        size_t bit = 0;
        for (int i = 0; i < layers; ++i) {
            const int length = (layers - i) * 4 + (compact ? 9 : 12);
            const int lo = 2 * i, hi = base - 1 - 2 * i;
            for (int edge = 0; edge < 4; ++edge) {
                for (int j = 0; j < length; ++j) {
                    for (int k = 0; k < 2; ++k) {
                        const size_t b = bit + size_t(edge) * size_t(length) * 2 + size_t(j) * 2 + size_t(k);
                        int x, y;
                        switch (edge) {
                            case 0: x = lo + k; y = lo + j; break;     // the left side, down
                            case 1: x = lo + j; y = hi - k; break;     // the bottom, right
                            case 2: x = hi - k; y = hi - j; break;     // the right side, up
                            default: x = hi - j; y = lo + k; break;    // the top, left
                        }
                        if (b < out.size()) {
                            out[b] = uint32_t(at[size_t(x)]) << 16 | uint32_t(at[size_t(y)]);
                        }
                    }
                }
            }
            bit += size_t(length) * 8;
        }
        return out;
    }

    void aztec_frame(BarcodeSymbol& s, bool compact, int layers, const std::vector<uint8_t>& mode_bits) {
        const int side = int(s.width);
        auto set = [&](int x, int y) { s.modules[size_t(y) * size_t(side) + size_t(x)] = 1; };
        // the bullseye: rings of distance 0, 2, 4 (6 in the full form) dark
        const int c = side / 2, ring = compact ? 5 : 7;
        for (int d = 0; d < ring; d += 2) {
            for (int t = c - d; t <= c + d; ++t) {
                set(t, c - d);
                set(t, c + d);
                set(c - d, t);
                set(c + d, t);
            }
        }
        // the orientation marks in the mode message's ring: three at the top
        // left, two at the top right, one at the bottom right
        set(c - ring, c - ring);
        set(c - ring + 1, c - ring);
        set(c - ring, c - ring + 1);
        set(c + ring, c - ring);
        set(c + ring, c - ring + 1);
        set(c + ring, c + ring - 1);
        // the mode message: the top from the left, the right side down, the
        // bottom from the right, the left side up, past the corners (and the
        // full form's centre line)
        const int per = compact ? 7 : 10;
        for (int i = 0; i < per; ++i) {
            const int off = compact ? c - 3 + i : c - 5 + i + i / 5;
            if (mode_bits[size_t(i)]) {
                set(off, c - ring);
            }
            if (mode_bits[size_t(i + per)]) {
                set(c + ring, off);
            }
            if (mode_bits[size_t(3 * per - 1 - i)]) {
                set(off, c + ring);
            }
            if (mode_bits[size_t(4 * per - 1 - i)]) {
                set(c - ring, off);
            }
        }
        // the reference grid of the full form: lines through the centre and
        // every 16 modules from it, alternate modules dark
        if (!compact) {
            const int base = 14 + 4 * layers;
            for (int i = 0, j = 0; i < base / 2 - 1; i += 15, j += 16) {
                for (int k = c & 1; k < side; k += 2) {
                    set(c - j, k);
                    set(c + j, k);
                    set(k, c - j);
                    set(k, c + j);
                }
            }
        }
    }

    // The nibbles' bits, each most significant first
    static void aztec_nibble_bits(const std::vector<unsigned>& nibbles, std::vector<uint8_t>& bits) {
        for (unsigned v : nibbles) {
            for (int i = 3; i >= 0; --i) {
                bits.push_back(uint8_t((v >> i) & 1));
            }
        }
    }

    std::vector<uint8_t> aztec_mode_bits(int layers, size_t words, bool compact) {
        std::vector<unsigned> mode;
        if (compact) {
            const unsigned v = unsigned(layers - 1) << 6 | unsigned(words - 1);
            mode = {v >> 4, v & 15};
        } else {
            const unsigned v = unsigned(layers - 1) << 11 | unsigned(words - 1);
            mode = {v >> 12, (v >> 8) & 15, (v >> 4) & 15, v & 15};
        }
        const GaloisField gf16(4, 0x13);
        std::vector<uint8_t> bits;
        aztec_nibble_bits(mode, bits);
        aztec_nibble_bits(gf16.check(mode, compact ? 5 : 6), bits);
        return bits;
    }

    BarcodeSymbol aztec_symbol(const std::vector<unsigned>& words, int layers, bool compact) {
        const int size = aztec::word_size(layers);
        const size_t total = aztec::capacity_bits(layers, compact) / size_t(size);
        const GaloisField gf(unsigned(size), aztec::field_polynomial(size));
        const std::vector<unsigned> check = gf.check(words, total - words.size());
        // the message: the layers' bits past whole words first (zeros), the
        // words, their checks
        std::vector<uint8_t> message(aztec::capacity_bits(layers, compact) % size_t(size), 0);
        auto put = [&](unsigned v, int n) {
            for (int i = n - 1; i >= 0; --i) {
                message.push_back(uint8_t((v >> i) & 1));
            }
        };
        for (unsigned w : words) {
            put(w, size);
        }
        for (unsigned w : check) {
            put(w, size);
        }
        const int side = aztec_side(layers, compact);
        BarcodeSymbol s;
        s.kind = BarcodeKind::aztec;
        s.width = s.height = uint32_t(side);
        s.modules.assign(size_t(side) * size_t(side), 0);
        const std::vector<uint32_t> at = aztec_bit_positions(layers, compact);
        for (size_t b = 0; b < message.size() && b < at.size(); ++b) {
            if (message[b]) {
                s.modules[size_t(at[b] & 0xFFFF) * size_t(side) + (at[b] >> 16)] = 1;
            }
        }
        aztec_frame(s, compact, layers, aztec_mode_bits(layers, words.size(), compact));
        s.quiet = 1;
        return s;
    }

    BarcodeSymbol aztec_rune(unsigned value) {
        const std::vector<unsigned> mode = {value >> 4, value & 15};
        const GaloisField gf16(4, 0x13);
        std::vector<uint8_t> bits;
        aztec_nibble_bits(mode, bits);
        aztec_nibble_bits(gf16.check(mode, 5), bits);
        for (size_t i = 0; i < bits.size(); ++i) {
            bits[i] = uint8_t(bits[i] ^ ((i & 1) == 0));
        }
        BarcodeSymbol s;
        s.kind = BarcodeKind::aztec;
        s.width = s.height = 11;
        s.modules.assign(121, 0);
        aztec_frame(s, true, 0, bits);
        s.quiet = 1;
        s.text = std::to_string(value);
        return s;
    }

    expected<BarcodeSymbol, error> aztec_encode(const std::vector<uint8_t>& data, const AztecOptions& o, std::string text) {
        using namespace aztec;
        if (data.empty()) {
            return unexpected(barcode_refused("barcode: no data"));
        }
        // 32 full layers hold 19968 bits, and no byte takes fewer than 2.5
        // (a pair of punctuation in 5 bits; 4 a digit as this encoder
        // writes): more bytes never fit, refused before they are made bits
        if (data.size() > capacity_bits(32, false) * 2 / 5) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than an Aztec symbol of 32 layers holds at its correction"));
        }
        const std::vector<uint8_t> bits = high_level(data);
        // the smallest symbol whose layers hold the stuffed words and the
        // checks asked; the bits stuffed once a word size (4 of them), not
        // once a layer count
        bool compact = false;
        int layers = 0;
        std::vector<unsigned> words;
        std::vector<unsigned> w;
        int stuffed = 0;   // the word size of w
        for (int pass = 0; pass < 2 && !layers; ++pass) {
            const bool c = pass == 0;
            if (c && !o.compact) {
                continue;
            }
            for (int l = 1; l <= (c ? 4 : 32); ++l) {
                const int size = word_size(l);
                if (size != stuffed) {
                    w = stuff(bits, size);
                    stuffed = size;
                }
                const size_t t = capacity_bits(l, c) / size_t(size);
                const size_t checks = (size_t(o.correction) * t + 99) / 100 + 3;
                if (w.size() + checks <= t && w.size() <= (c ? 64u : 2048u)) {
                    compact = c;
                    layers = l;
                    words = std::move(w);
                    break;
                }
            }
        }
        if (!layers) {
            return unexpected(error(errc::too_large, 0, "barcode: more data than an Aztec symbol of 32 layers holds at its correction"));
        }
        BarcodeSymbol s = aztec_symbol(words, layers, compact);
        s.data = std::string(reinterpret_cast<const char*>(data.data()), data.size());
        s.text = std::move(text);
        return s;
    }
}
