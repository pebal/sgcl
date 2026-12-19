//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Every symbology of barcode on any data: the first byte picks it (and an
// Aztec symbol's correction and form, a PDF417 symbol's level, columns and
// form); the rest is the data (made digits for
// the symbologies of digits, by the byte's value mod 10, half the time). A
// symbol made must be of a size its symbology has, its modules within it,
// its image and SVG made; Code 128's characters must read back from its
// modules to a correct checksum; an EAN or UPC's text must carry its check
// digit; a PDF417 symbol's rows must be three lines alike, of its width's
// columns, its start pattern first, its codewords' Reed–Solomon zero at
// 3^1..3^k read back through the pattern table; data refused must be
// refused with invalid_argument or too_large. A text past what a linear
// symbol holds at entry (Code 128 398 characters, GS1-128 80, ITF 82
// digits: DESIGN 1009, round 1) is too_large; a Code 128 symbol made has at
// most Code128MostValues after its start; a GS1-128 symbol made carries at
// most 48 data characters.
#include <sgcl/codec/codec.h>
#include <src/codec/detail/barcode_linear.h>   // the symbols' tables read (the library's, DESIGN 571)
#include <src/codec/detail/pdf417_patterns.h>

#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const unsigned which = data[0] % 10;
    const bool digits = data[0] & 0x80;
    ++data;
    --size;
    // at most 4000 bytes (the symbols' work), past every linear bound: a
    // text the bound refuses at entry is too_large (DESIGN 1009, round 1)
    std::string s(reinterpret_cast<const char*>(data), std::min<size_t>(size, 4000));
    const bool past = (which == 0 && s.size() > 2 * (codec::detail::Code128MostValues - 1)) ||
                      (which == 1 && s.size() > codec::detail::Gs1_128MostCharacters * 5 / 3) || (which == 6 && s.size() > codec::detail::ItfMostDigits);
    if (digits && which >= 2 && which <= 6) {
        for (char& c : s) {
            c = char('0' + uint8_t(c) % 10);
        }
    }
    const string text(s.data(), s.size());
    expected<codec::barcode, codec::error> r = unexpected(codec::error());
    switch (which) {
        case 0: r = codec::barcode::code128(text); break;
        case 1: r = codec::barcode::gs1_128(text); break;
        case 2: r = codec::barcode::ean13(text); break;
        case 3: r = codec::barcode::ean8(text); break;
        case 4: r = codec::barcode::upca(text); break;
        case 5: r = codec::barcode::upce(text); break;
        case 6: r = codec::barcode::itf(text); break;
        case 7: r = codec::barcode::datamatrix(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())); break;
        case 9: {
            const int level = size ? int(data[0] % 10) - 1 : -1;
            const uint32_t columns = size > 1 ? data[1] % 31 : 0;
            const bool compact = size > 2 && (data[2] & 1);
            r = codec::barcode::pdf417(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()), {.level = level, .columns = columns, .compact = compact});
            if (r) {
                const codec::barcode& p = *r;
                check(p.height() % 3 == 0 && p.height() >= 9 && p.height() <= 270);
                const uint32_t cols = compact ? (p.width() - 1) / 17 - 2 : (p.width() - 35) / 17 - 2;
                check(cols >= 1 && cols <= 30 && (columns == 0 || cols == columns));
                check(p.width() == (compact ? 17 * (cols + 2) + 1 : 17 * (cols + 2) + 35));
                // the codewords back through the table, row after row
                std::vector<unsigned> words;
                int lvl = -1;
                for (uint32_t row = 0; row < p.height() / 3; ++row) {
                    auto pattern = [&](uint32_t at) {
                        uint32_t v = 0;
                        for (uint32_t i = 0; i < 17; ++i) {
                            v = v << 1 | uint32_t(p.dark(at + i, 3 * row));
                        }
                        return v;
                    };
                    for (uint32_t y = 1; y < 3; ++y) {
                        for (uint32_t x = 0; x < p.width(); ++x) {
                            check(p.dark(x, 3 * row + y) == p.dark(x, 3 * row));
                        }
                    }
                    check(pattern(0) == 0x1fea8);
                    auto value = [&](uint32_t at) {
                        const uint32_t v = pattern(at);
                        for (unsigned k = 0; k < 929; ++k) {
                            if ((0x10000u | codec::detail::Pdf417Patterns[row % 3][k]) == v) {
                                return int(k);
                            }
                        }
                        return -1;
                    };
                    const int left = value(17);
                    check(left >= 0);
                    if (row % 3 == 1) {
                        const unsigned rows = p.height() / 3;
                        lvl = int((unsigned(left) - 30 * (row / 3) - (rows - 1) % 3) / 3);
                    }
                    for (uint32_t c = 0; c < cols; ++c) {
                        const int v = value(34 + 17 * c);
                        check(v >= 0);
                        words.push_back(unsigned(v));
                    }
                }
                check(lvl >= 0 && lvl <= 8 && (level < 0 || lvl == level));
                unsigned root = 1;
                for (size_t j = 1; j <= (size_t(2) << lvl); ++j) {
                    root = root * 3 % 929;
                    uint64_t sum = 0;
                    for (unsigned c : words) {
                        sum = (sum * root + c) % 929;
                    }
                    check(sum == 0);
                }
                check(words.size() <= 928 && words[0] == words.size() - (size_t(2) << lvl));
            }
            break;
        }
        default: {
            const int correction = 5 + (size ? data[0] % 91 : 0);
            r = codec::barcode::aztec(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()), {.correction = correction, .compact = !(size && data[0] & 1)});
            break;
        }
    }
    if (!r) {
        check(r.error().code() == codec::errc::invalid_argument || r.error().code() == codec::errc::too_large);
        check(!past || r.error().code() == codec::errc::too_large);
        return 0;
    }
    check(!past);
    if (which <= 1) {
        // the start, at most Code128MostValues, the stop of 13 modules
        check(r->width() <= 11 * (1 + codec::detail::Code128MostValues) + 13);
    }
    check(which != 1 || r->data().size() <= codec::detail::Gs1_128MostCharacters);   // the leading FNC1 not sent
    const codec::barcode& b = *r;
    check(b.width() > 0 && b.height() > 0);
    check(b.linear() == (which <= 6));
    check(which != 9 || b.type() == codec::barcode::kind::pdf417);
    if (which == 7) {
        check(b.width() == b.height() && b.width() >= 10 && b.width() <= 144);
    }
    if (which == 8) {
        check(b.width() == b.height() && b.width() >= 15 && b.width() <= 151);
    }
    size_t dark = 0;
    for (uint32_t y = 0; y < b.height(); ++y) {
        for (uint32_t x = 0; x < b.width(); ++x) {
            dark += b.dark(x, y);
        }
    }
    check(dark > 0);
    if (b.width() * b.height() < 40000) {
        const codec::image im = b.to_image(1);
        check(im.width() == b.width() + 2 * b.quiet_zone());
        check(b.to_svg().size() > 0);
    }
    if (which <= 1) {
        // the characters back from the modules, and their checksum
        std::string bits;
        for (uint32_t x = 0; x < b.width(); ++x) {
            bits += b.dark(x, 0) ? '1' : '0';
        }
        std::vector<int> v;
        for (size_t at = 0; at + 11 <= bits.size(); at += 11) {
            std::string wd;
            size_t i = at;
            for (int e = 0; e < 6; ++e) {
                const char c = bits[i];
                size_t n = 0;
                while (i < bits.size() && bits[i] == c) {
                    ++i;
                    ++n;
                }
                wd += char('0' + n);
            }
            int found = -1;
            for (int k = 0; k < 107; ++k) {
                if (std::string(codec::detail::Code128Patterns[k]).substr(0, 6) == wd) {
                    found = k;
                }
            }
            check(found >= 0);
            v.push_back(found);
            if (found == 106) {
                break;
            }
        }
        check(v.size() >= 3 && v.back() == 106);
        int sum = v[0];
        for (size_t i = 1; i + 2 < v.size(); ++i) {
            sum += int(i) * v[i];
        }
        check(sum % 103 == v[v.size() - 2]);
    }
    if (which >= 2 && which <= 4) {
        const std::string t(b.text().data(), b.text().size());
        check(t.back() - '0' == codec::detail::gtin_check(t.substr(0, t.size() - 1)));
    }
    return 0;
}
