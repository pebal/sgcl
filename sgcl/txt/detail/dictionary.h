//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// The words of the scripts written without spaces between them (DESIGN 538,
// [27]). UAX #14 (rule LB1) and UAX #29 leave Thai, Lao, Khmer and Burmese to
// a dictionary of the language, and the words of Chinese and Japanese too;
// without one a run of Thai never breaks into lines and every letter of it
// is a word. The dictionaries are the optional headers of
// sgcl/txt/dictionaries/, which register themselves when they are included
// (the registry is the library's, one a process); word_breaks, words,
// line_breaks and wrap then cut a run of the script by its words. A program
// that includes none pays one comparison a word below U+0E00 and one call a
// word above it. The reader and the cut (src/txt/detail/dictionary.cpp) are
// the library's.
//
// A dictionary is a minimal acyclic automaton over the code points of its
// words (the generator, tools/dictionary_tables.py, builds it): the edges of
// a state lie together, each edge a label, whether a word ends with it, and
// where the state it leads to begins. The scripts of South-East Asia label an
// edge by a code point's distance from the start of its block (one byte;
// 0xFE is ZWNJ and 0xFF ZWJ, which their words may hold); Chinese and
// Japanese by the code point itself, with the cost of the word that ends
// there.
namespace sgcl::inline v1::txt::detail {
    struct Dictionary {
        uint8_t slot;                 // which of the dictionaries (DictThai...)
        char32_t base;                // South-East Asia: the first code point of the block
        // South-East Asia: label << 24 | accept << 23 | last << 22 | target
        const uint32_t* edges;
        // Chinese and Japanese: label (21 bits) | accept << 21 | last << 22
        // | cost << 23 (8 bits) | count << 31 (9 bits) | target << 40 (24 bits)
        const uint64_t* wide;
        // the edges of the start, by label (South-East Asia: 256 of them,
        // edge + 1) or by code point (two stages of 64, edge + 1)
        const uint32_t* root;
        const uint16_t* root_index;
        char32_t root_limit;
        uint8_t longest;              // the most code points a word has
        uint8_t unknown_cost;         // Chinese and Japanese: a character no word holds
    };

    enum : uint8_t { DictThai, DictLao, DictKhmer, DictBurmese, DictCjk, DictCount };

    // What the headers of sgcl/txt/dictionaries/ call when they are
    // included (an inline variable's initializer)
    SGCL_API bool register_dictionary(const Dictionary* d) noexcept;

    // The dictionary in the program whose run a code point belongs to, or
    // nullptr (above U+0E00: below it no script has one)
    SGCL_API const Dictionary* registered_dictionary(char32_t c) noexcept;

    SGCL_INLINE_HOT const Dictionary* dictionary_of(char32_t c) noexcept {
        return c < 0x0E00 ? nullptr : registered_dictionary(c);
    }

    // Which of the dictionaries a code point's run belongs to, or DictCount.
    // A run of South-East Asia is the letters and marks of the script (the
    // code points of line-break class SA: no digit, no punctuation); one of
    // Chinese and Japanese is the ideographs, the kana and the length mark.
    SGCL_API uint8_t dictionary_slot(char32_t c) noexcept;

    // The end of the word of a dictionary's script that begins at `pos`, in
    // bytes (src/txt/detail/dictionary.cpp says how it is cut)
    SGCL_API size_t dictionary_word_end(const Dictionary& d, std::string_view text, size_t pos) noexcept;
}
