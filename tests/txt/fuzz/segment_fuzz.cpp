//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The word and line boundaries with the dictionaries in the program
// (sgcl/txt/dictionaries/, DESIGN 538 [27]), over text from outside: each
// byte of the input picks a code point from an alphabet the dictionaries
// care about (Thai, Lao, Khmer, Myanmar, Han, kana, their marks, spaces,
// digits, Latin, ZWJ, and a byte that is no UTF-8), so that the runs the
// dictionaries cut are long and varied (the first 256 KB of the input, up
// to a megabyte of text); or, with the first byte odd, the input is the
// text as it stands (up to 1 MiB), in a buffer of exactly its size. What
// must hold, for word_breaks, words and line_breaks:
//   - the boundaries go strictly forward and end at the end of the text;
//   - every one falls between two grapheme clusters;
//   - every word of words is a segment of word_breaks;
//   - wrap's lines are the text again, in order, less the spaces it breaks at.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/segment_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/dictionaries/all.h>
#include <sgcl/txt/segment.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <set>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr char32_t Alphabet[] = {
        0x0E01, 0x0E32, 0x0E29, 0x0E44, 0x0E17, 0x0E22, 0x0E40, 0x0E1B, 0x0E47, 0x0E19, 0x0E35, 0x0E48, 0x0E21,
        0x0E46, 0x0E2F, 0x0E31, 0x0E49, 0x0E07, 0x0E27, 0x0E0A, 0x0E2D, 0x0E50, 0x0E3F,
        0x0E9E, 0x0EB2, 0x0EAA, 0x0EA5, 0x0EC0, 0x0E9B, 0x0EB1, 0x0E99, 0x0EC8,
        0x1797, 0x17B6, 0x179F, 0x1781, 0x17D2, 0x1798, 0x17C2, 0x179A, 0x1787,
        0x1019, 0x103C, 0x1014, 0x103A, 0x1019, 0x102C, 0x1018, 0x101E, 0x1005, 0x1000,
        0x6211, 0x4EEC, 0x662F, 0x4E2D, 0x56FD, 0x4EBA, 0x7231, 0x548C, 0x5E73, 0x6771, 0x4EAC, 0x90FD, 0x00020000,
        0x3042, 0x306E, 0x3067, 0x3059, 0x30AB, 0x30BF, 0x30CA, 0x30FC, 0x3005, 0xFF71,
        0x0020, 0x0031, 0x0061, 0x002E, 0x200D, 0x200C, 0x0300, 0x3002, 0xFF0C,
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3)
        return 0;
    }
    std::string built;
    if (data[0] & 1) {
        built.assign(reinterpret_cast<const char*>(data) + 1, size - 1);
    } else {
        for (size_t i = 1; i < size && i <= (size_t(1) << 18); ++i) {
            uint8_t b = data[i];
            if (b == 0xFF) {
                built += '\xC3';                                     // a lead with no trail
                continue;
            }
            char32_t c = Alphabet[b % std::size(Alphabet)];
            char buf[utf8::max_width];
            built.append(buf, utf8::encode(c, buf));
        }
    }
    sgcl_fuzz::exact bytes(built);
    auto text = bytes.chars();
    for (int which = 0; which < 3; ++which) {
        size_t at = 0;
        auto walk = [&](auto range) {
            for (auto it = range.begin(); it != range.end(); ++it) {
                check(it.pos() == at || which == 2);
                size_t end = it.pos() + it.size();
                check(end > it.pos());
                // a boundary falls between two clusters, but for a line
                // break after a space or a zero width space before a mark:
                // UAX #14 keeps a mark with what it follows except SP and ZW
                // (LB9 and LB10: the mark is AL there, and LB18 and LB8 break
                // after them), where UAX #29 keeps the mark in the space's
                // cluster (GB9, GB9a); LineBreakTest.txt has such breaks (0020 ÷ 0308)
                bool after_space = which == 1 && end > 0
                    && (text[end - 1] == ' ' || (end >= 3 && std::string_view(text.data() + end - 3, 3) == "\u200B"));
                // and a word may end after a prepended character (U+0600:
                // Prepend joins what follows into its cluster, GB9b, where the
                // word rules break before what is no letter or digit, WB999)
                bool after_prepend = which != 1 && end > 0 && [&] {
                    size_t k = end - 1;
                    while (k > 0 && end - k < 4 && (uint8_t(text[k]) & 0xC0) == 0x80) {
                        --k;
                    }
                    auto c = utf8::decode(std::string_view(text.data(), end), k).first;
                    return txt::detail::gcb_of(c) == txt::detail::Gcb::prepend;
                }();
                check(after_space || after_prepend || txt::grapheme_start(text, end) == end);
                at = end;
            }
        };
        if (which == 0) {
            walk(txt::word_breaks(text));
            check(at == text.size());
        } else if (which == 1) {
            walk(txt::line_breaks(text));
            check(at == text.size());
        } else {
            std::set<size_t> segments;
            auto all = txt::word_breaks(text);
            for (auto it = all.begin(); it != all.end(); ++it) {
                segments.insert(it.pos());
            }
            auto ws = txt::words(text);
            for (auto it = ws.begin(); it != ws.end(); ++it) {
                check(segments.count(it.pos()) == 1);
            }
        }
    }
    if (data[0] & 1) {
        return 0;                    // a text as it stands may hold any break: the lines are checked on the alphabet
    }
    std::string again;
    for (auto& line : txt::wrap(text, 7)) {
        again += std::string(line.as_string_view());
    }
    // wrap drops the spaces where it breaks a line, so the lines are the
    // text with some of its spaces gone, in order
    std::string squeezed, rejoined;
    for (char c : built) {
        if (c != ' ' && c != '\n') {
            squeezed += c;
        }
    }
    for (char c : again) {
        if (c != ' ' && c != '\n') {
            rejoined += c;
        }
    }
    check(squeezed == rejoined);
    return 0;
}
