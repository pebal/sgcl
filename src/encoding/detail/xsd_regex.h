//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): XML Schema's regular
// expressions (Part 2, Appendix F) translated to txt::regex's syntax. The
// dialect has no anchors (a pattern matches a whole value: the caller asks
// full_match), character-class subtraction ("[a-z-[aeiou]]"), the name
// escapes \i \c, Unicode blocks (\p{IsBasicLatin}) and every one of `^ $ { }`
// outside a class an ordinary character or an error, which txt::regex
// reads otherwise; so every class is made here as a set of code-point
// ranges (subtraction and negation done on the sets) and written out as
// ranges, every character as \x{...}, groups as (?:...): what reaches
// txt::regex has no construct whose meaning differs between the two.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // A set of code points: sorted, disjoint, non-adjacent ranges
    class XsdCharSet {
    public:
        using Range = std::pair<char32_t, char32_t>;

        void add(char32_t lo, char32_t hi);
        // A range after every range the set holds (lo past their ends): no sort
        void append(char32_t lo, char32_t hi);
        void add(const XsdCharSet& s);
        // The set of any ranges (in any order, overlapping): one sort
        static XsdCharSet of(std::vector<Range> ranges);
        // The code points of 0..0x10FFFF not in the set
        XsdCharSet complement() const;
        // The code points of the set not in s
        XsdCharSet minus(const XsdCharSet& s) const;
        bool contains(char32_t c) const noexcept;

        const std::vector<Range>& ranges() const noexcept {
            return _r;
        }

        bool empty() const noexcept {
            return _r.empty();
        }

    private:
        void _normalize();
        std::vector<Range> _r;
    };

    // The pattern in txt::regex's syntax, or the reason it is no pattern
    // of XML Schema (`error` set, `out` unspecified). Quantifier counts past
    // `max_count` are refused here (txt::regex's ceilings refuse the
    // program they would spell out, later, the caller's budget), and so is
    // a translation past `max_output` bytes (a class of a category is its
    // ranges, a few kilobytes, and a pattern repeating one multiplies them:
    // the caller's budget of the patterns' memory). `work`, when given,
    // gets the steps the translation took besides its output's bytes: the
    // ranges of every set made (an escape's, a class's before and after its
    // subtractions and negation, a set written out), which classes of
    // categories subtracted from one another make without writing them
    bool xsd_regex_translate(std::string_view pattern, std::string& out, std::string& error, uint32_t max_count = 100000, size_t max_output = size_t(4) << 20,
                             uint64_t* work = nullptr);

    // The sets of the multi-character escapes and the properties, for the
    // translation and for tests: \i \c (XML 1.0's name characters), \d,
    // \w, \s; a category (L, Lu, ..., Cn) or a block (IsBasicLatin); false
    // when the name is none
    const XsdCharSet& xsd_name_start_chars();
    const XsdCharSet& xsd_name_chars();
    bool xsd_property(std::string_view name, XsdCharSet& out);
}
