//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/properties.h>
#include <sgcl/txt/detail/regex_tables.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The pattern read into a tree. Everything here is constexpr and holds no
// managed object, so the same parser runs twice: once where the program is
// compiled, over a literal, only to say whether the pattern is well formed,
// and once where it runs, to build something. That is what format.h does
// with its pattern, and it is the reason a bad literal is a message from
// the compiler rather than an empty optional at the customer's.
//
// What the parser refuses is as much of the design as what it accepts. A
// backreference and a lookaround are not missing features: an engine that
// walks the text once, carrying every alternative at the same time, cannot
// have either, and the whole point of walking it once is that the time is
// linear in the length of the text. So they are rejected by name, with the
// reason, rather than quietly parsed and then failed on.
namespace sgcl::inline v1::txt::detail {
    // What a pattern may not exceed. None of these is a limit of the
    // algorithm; they are the line past which a pattern is more likely a
    // mistake or an attack than a question, and they keep the parser's
    // own recursion and the program's arrays bounded.
    inline constexpr size_t MaxRegexDepth = 200;         // ( and [ nested
    inline constexpr size_t MaxRegexRepeat = 1000;       // the n and m of {n,m}
    inline constexpr size_t MaxRegexGroups = 250;        // the ( ) that capture
    inline constexpr size_t MaxRegexInsts = 20000;       // the program, after {n,m} is spelled out

    // Turns of a spelled-out repetition, counted whether or not the turn
    // wrote anything. MaxRegexInsts cannot stand in for this: the ceiling is
    // raised where an instruction is written, so a body that writes none —
    // (?:), (?i:), a group holding nothing but a flag — never reaches it and
    // its turns multiply through the nesting unchecked. Nothing that fits in
    // MaxRegexInsts comes anywhere near this number: a turn that writes at
    // least one instruction can happen 20000 times at most, and the rest is
    // room for the nesting.
    inline constexpr size_t MaxRegexExpansion = 100000;

    // Nodes the compiler visits, a turn of a repetition visiting its body
    // again. The two ceilings above leave out a node that writes nothing
    // and takes no turn — a{0}, (?:) — and such nodes inside a repetition
    // are visited once a turn: (?:(?:a{0}a{0}…×25 000){315}){315}, 100 KB,
    // was 2.5·10⁹ visits and seconds of compiling before an answer (the
    // audit of 2026-10-09, txt-unicode 7). A program within MaxRegexInsts
    // and MaxRegexExpansion is a few visits an instruction or a turn, far
    // below this.
    inline constexpr size_t MaxRegexVisits = 1000000;

    enum class RegexFault : uint8_t {
        none,
        unclosed_group,
        unopened_group,
        unclosed_class,
        empty_class,
        trailing_backslash,
        unknown_escape,
        backreference,
        lookaround,
        atomic_group,
        conditional,
        possessive,
        nothing_to_repeat,
        double_repeat,
        reversed_repeat,
        repeat_too_large,
        bad_class_range,
        boundary_in_class,
        bad_property,
        unknown_property,
        bad_escape_value,
        bad_group_name,
        duplicate_group_name,
        bad_flag,
        too_deep,
        too_many_groups,
        too_large,
        too_deep_for_stack,   // too_deep where the thread's stack left is under the library's reserve (DESIGN 1622)
    };

    // One sentence a person can act on. The position is added by whoever
    // reports it, since it is the same sentence wherever it happens.
    constexpr const char* text_of(RegexFault f) noexcept {
        switch (f) {
        case RegexFault::none:                 return "";
        case RegexFault::unclosed_group:       return "a '(' with no ')' after it";
        case RegexFault::unopened_group:       return "a ')' with no '(' before it";
        case RegexFault::unclosed_class:       return "a '[' with no ']' after it";
        case RegexFault::empty_class:          return "an empty class: a ']' of its own is a literal only when it is written '\\]'";
        case RegexFault::trailing_backslash:   return "a '\\' at the end of the pattern, with nothing to escape";
        case RegexFault::unknown_escape:       return "an escape this engine does not know";
        case RegexFault::backreference:        return "a backreference: this engine matches in time linear in the length of the text, carrying every alternative at once, and nothing in it can be asked to repeat what another part matched";
        case RegexFault::lookaround:           return "a lookahead or a lookbehind: this engine matches in time linear in the length of the text, in one pass, and a lookaround cannot be had that way";
        case RegexFault::atomic_group:         return "an atomic group: it exists to cut a backtracking engine short, and there is no backtracking here to cut";
        case RegexFault::conditional:          return "a conditional group: it asks whether another group matched, which is a backreference by another name, and a backreference is what an engine of linear time cannot have";
        case RegexFault::possessive:           return "a possessive quantifier: it exists to cut a backtracking engine short, and there is no backtracking here to cut";
        case RegexFault::nothing_to_repeat:    return "a quantifier with nothing before it to repeat";
        case RegexFault::double_repeat:        return "a quantifier on a quantifier";
        case RegexFault::reversed_repeat:      return "a count whose bounds are reversed: in '{n,m}' n may not be greater than m";
        case RegexFault::repeat_too_large:     return "a repetition count past the engine's limit";
        case RegexFault::bad_class_range:      return "a range inside a class whose end comes before its start";
        case RegexFault::boundary_in_class:    return "'\\b' inside a class: a word boundary is a place, not a character";
        case RegexFault::bad_property:         return "a '\\p' without a '{name}' after it";
        case RegexFault::unknown_property:     return "a property no general category and no script goes by";
        case RegexFault::bad_escape_value:     return "an escape whose digits are not a code point";
        case RegexFault::bad_group_name:       return "a group name that is not a letter followed by letters, digits and underscores";
        case RegexFault::duplicate_group_name: return "two groups of the same name";
        case RegexFault::bad_flag:             return "a flag this engine does not know: only 'i', 'm' and 's'";
        case RegexFault::too_deep:             return "a pattern nested deeper than the engine allows";
        case RegexFault::too_many_groups:      return "more capturing groups than the engine allows";
        case RegexFault::too_large:            return "a pattern that spells out to more instructions than the engine allows";
        case RegexFault::too_deep_for_stack:   return "a pattern nested deeper than the thread's stack holds: the stack left at this group is under the library's reserve";
        }
        return "";
    }

    // The faults that are not mistakes of spelling but of kind: what the
    // pattern asked for cannot exist in an engine of this shape. They get
    // one line of their own where the compiler reports a bad literal,
    // because that is the one a reader needs to be told the reason for.
    SGCL_INLINE_HOT constexpr bool asks_for_backtracking(RegexFault f) noexcept {
        return f == RegexFault::backreference || f == RegexFault::lookaround
            || f == RegexFault::atomic_group || f == RegexFault::conditional
            || f == RegexFault::possessive;
    }

    struct RegexFaultAt {
        RegexFault fault = RegexFault::none;
        size_t at = 0;

        SGCL_INLINE_HOT constexpr explicit operator bool() const noexcept {
            return fault != RegexFault::none;
        }
    };

    //--------------------------------------------------------------------
    // A class of code points: [a-z], \d, \p{Lu}, and the negations.
    //
    // Not a set of ranges. \p{L} as ranges is some 700 of them and \p{Lo}
    // alone would cost more to spell out than the two-stage table already
    // in properties.h answers in two reads; walking 0..10FFFF to build one
    // would cost milliseconds at every compile. So a class stays a short
    // list of questions — a range, a set of general categories, a script,
    // a word character, a space — and asks them in order. The list is one
    // or two items long in nearly every pattern.
    //
    // What makes that cheap is the bitmap: the answer for the 128 ASCII
    // code points is worked out once, with the negation and the folding
    // already in it, so the common case is a shift and a test and the
    // items are only reached above U+007F.
    enum class ClassKind : uint8_t {
        range,        // lo..hi
        categories,   // a bit per general category
        script,       // one script
        word,         // a letter, a number or '_' — what \w is and what a \b boundary is drawn around
        space,        // White_Space, which core's unicode answers
    };

    struct ClassItem {
        ClassKind kind = ClassKind::range;
        bool negate = false;      // \P{...}, \D, \W, \S: this item alone, not the class
        uint16_t script = 0;
        char32_t lo = 0;
        char32_t hi = 0;
        uint32_t categories = 0;  // a bit per value of enum category
    };
    // the script beside the two flags rather than after the categories: 16
    // bytes an item, not 20 (a class of many items is one a pattern byte)
    static_assert(sizeof(ClassItem) == 16, "a class item is 16 bytes");

    // The mask of every category whose two-letter code begins with the
    // given letter. Cn (unassigned) is zero in the enum and belongs to C,
    // which is why this is a loop over the names and not a pair of bounds.
    constexpr uint32_t categories_of_group(char letter) noexcept {
        uint32_t mask = 0;
        for (size_t i = 0; i < std::size(CategoryNames); ++i) {
            if (CategoryNames[i][0] == letter) {
                mask |= uint32_t(1) << i;
            }
        }
        return mask;
    }

    SGCL_INLINE_HOT constexpr bool is_word_point(char32_t c) noexcept {
        if (c < 0x80) {
            return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z')
                || (c >= U'0' && c <= U'9') || c == U'_';
        }
        auto k = category_of_fn(c);
        return (k >= category::uppercase_letter && k <= category::other_letter)
            || (k >= category::decimal_number && k <= category::other_number);
    }

    constexpr bool item_holds(const ClassItem& it, char32_t c) noexcept {
        bool in = false;
        switch (it.kind) {
        case ClassKind::range:
            in = c >= it.lo && c <= it.hi;     // negated only as \P{ASCII}
            break;
        case ClassKind::categories:
            in = (it.categories >> uint32_t(category_of_fn(c))) & 1;
            break;
        case ClassKind::script:
            in = uint16_t(script_of_fn(c)) == it.script;
            break;
        case ClassKind::word:
            in = is_word_point(c);
            break;
        case ClassKind::space:
            in = unicode::is_space(c);
            break;
        }
        return in != it.negate;
    }

    // The code points equal_fold makes equal to c other than c, its lower
    // and its upper: k for the Kelvin sign is its lower, but the Kelvin
    // sign for k is neither, and σ and ς meet only through Σ. Under (?i) a
    // literal compares by equal_fold, and a class has to hold what the
    // literal would match: [σ] missed ς, [K] the Kelvin sign and [a-z] the
    // long s while σ, K and s matched them (the audit of 2026-10-09,
    // txt-unicode 11; the closure of UTS #18 RL1.5, as RE2 builds it).
    // Read off the case tables of core (Unicode 16.0), with the four pairs
    // the simple case folding joins and the mappings do not (ϑ and ϴ,
    // U+0390 and U+1FD3, U+03B0 and U+1FE3, U+FB05 and U+FB06), and checked
    // against equal_fold by a test that walks every code point (Regex_Tests,
    // FoldPartnersAreEveryCodePointEqualFoldJoins), which fails on a new
    // version that adds a partner sharing a mapping; one sharing none is
    // caught by equal_fold's own test against CaseFolding.txt
    // (TextBoundary_Tests.EqualFoldIsTheSimpleCaseFolding), and then
    // belongs here and in folded_apart.
    struct FoldPartner {
        char32_t c;
        char32_t other[2];       // zero where there is one
    };

    inline constexpr FoldPartner FoldPartners[] = {
            {0x004B, {0x212A}},
            {0x0053, {0x017F}},
            {0x006B, {0x212A}},
            {0x0073, {0x017F}},
            {0x00B5, {0x03BC}},
            {0x00C5, {0x212B}},
            {0x00DF, {0x1E9E}},
            {0x00E5, {0x212B}},
            {0x017F, {0x0073}},
            {0x01C4, {0x01C5}},
            {0x01C6, {0x01C5}},
            {0x01C7, {0x01C8}},
            {0x01C9, {0x01C8}},
            {0x01CA, {0x01CB}},
            {0x01CC, {0x01CB}},
            {0x01F1, {0x01F2}},
            {0x01F3, {0x01F2}},
            {0x0345, {0x03B9, 0x1FBE}},
            {0x0390, {0x1FD3}},
            {0x0392, {0x03D0}},
            {0x0395, {0x03F5}},
            {0x0398, {0x03D1, 0x03F4}},
            {0x0399, {0x0345, 0x1FBE}},
            {0x039A, {0x03F0}},
            {0x039C, {0x00B5}},
            {0x03A0, {0x03D6}},
            {0x03A1, {0x03F1}},
            {0x03A3, {0x03C2}},
            {0x03A6, {0x03D5}},
            {0x03A9, {0x2126}},
            {0x03B0, {0x1FE3}},
            {0x03B2, {0x03D0}},
            {0x03B5, {0x03F5}},
            {0x03B8, {0x03D1, 0x03F4}},
            {0x03B9, {0x0345, 0x1FBE}},
            {0x03BA, {0x03F0}},
            {0x03BC, {0x00B5}},
            {0x03C0, {0x03D6}},
            {0x03C1, {0x03F1}},
            {0x03C2, {0x03C3}},
            {0x03C3, {0x03C2}},
            {0x03C6, {0x03D5}},
            {0x03C9, {0x2126}},
            {0x03D0, {0x03B2}},
            {0x03D1, {0x03B8, 0x03F4}},
            {0x03D5, {0x03C6}},
            {0x03D6, {0x03C0}},
            {0x03F0, {0x03BA}},
            {0x03F1, {0x03C1}},
            {0x03F4, {0x0398, 0x03D1}},
            {0x03F5, {0x03B5}},
            {0x0412, {0x1C80}},
            {0x0414, {0x1C81}},
            {0x041E, {0x1C82}},
            {0x0421, {0x1C83}},
            {0x0422, {0x1C84, 0x1C85}},
            {0x042A, {0x1C86}},
            {0x0432, {0x1C80}},
            {0x0434, {0x1C81}},
            {0x043E, {0x1C82}},
            {0x0441, {0x1C83}},
            {0x0442, {0x1C84, 0x1C85}},
            {0x044A, {0x1C86}},
            {0x0462, {0x1C87}},
            {0x0463, {0x1C87}},
            {0x1C80, {0x0432}},
            {0x1C81, {0x0434}},
            {0x1C82, {0x043E}},
            {0x1C83, {0x0441}},
            {0x1C84, {0x0442, 0x1C85}},
            {0x1C85, {0x0442, 0x1C84}},
            {0x1C86, {0x044A}},
            {0x1C87, {0x0463}},
            {0x1C88, {0xA64B}},
            {0x1E60, {0x1E9B}},
            {0x1E61, {0x1E9B}},
            {0x1E9B, {0x1E61}},
            {0x1FBE, {0x0345, 0x03B9}},
            {0x1FD3, {0x0390}},
            {0x1FE3, {0x03B0}},
            {0x2126, {0x03A9}},
            {0x212A, {0x004B}},
            {0x212B, {0x00C5}},
            {0xA64A, {0x1C88}},
            {0xA64B, {0x1C88}},
            {0xFB05, {0xFB06}},
            {0xFB06, {0xFB05}},
    };

    // Between the Angstrom sign and the ligatures the table has only the
    // two Cyrillic rows U+A64A and U+A64B, so the code points a class under
    // (?i) tests most — CJK, Hangul, Kana — pass the search by (below)
    inline constexpr bool FoldPartnersGapHolds = [] {
        for (const auto& p : FoldPartners) {
            if (p.c > 0x212B && p.c < 0xFB05 && (p.c | 1) != 0xA64B) {
                return false;
            }
        }
        return true;
    }();
    static_assert(FoldPartnersGapHolds, "a fold partner row between U+212B and U+FB05: widen fold_partners' early return");

    // Every code point equal_fold makes equal to c, other than c itself,
    // into out (room for four); how many. U+0130 and U+0131 are equal to
    // themselves alone (core's equal_fold, the simple case folding).
    constexpr size_t fold_partners(char32_t c, char32_t* out) noexcept {
        if ((c | 1) == 0x131) {
            return 0;
        }
        size_t n = 0;
        char32_t lower = unicode::to_lower(c);
        char32_t upper = unicode::to_upper(c);
        if (lower != c) {
            out[n++] = lower;
        }
        if (upper != c && upper != lower) {
            out[n++] = upper;
        }
        if (c < FoldPartners[0].c || c > FoldPartners[std::size(FoldPartners) - 1].c
            || (c > 0x212B && c < 0xFB05 && (c | 1) != 0xA64B)) {
            return n;
        }
        size_t lo = 0, hi = std::size(FoldPartners);
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (FoldPartners[mid].c < c) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo < std::size(FoldPartners) && FoldPartners[lo].c == c) {
            for (char32_t other : FoldPartners[lo].other) {
                if (other) {
                    out[n++] = other;
                }
            }
        }
        return n;
    }

    // A set of the 128 ASCII code points, a bit each
    struct Ascii128 {
        uint64_t w[2] = {};

        SGCL_INLINE_HOT constexpr void add(const Ascii128& o) noexcept {
            w[0] |= o.w[0];
            w[1] |= o.w[1];
        }

        SGCL_INLINE_HOT constexpr void flip() noexcept {
            w[0] = ~w[0];
            w[1] = ~w[1];
        }
    };

    // What the items ask of ASCII, read off the tables once rather than
    // asked of each code point at each class: 128 lookups of each kind,
    // computed where the header is compiled. Sealing a class was 128
    // questions of every item, and of the fold's partners besides
    // (fix-regex-class-memory: about 750 ns for each '.' of I-Regexp,
    // [^\n\r], before the classes were kept once); it is now a few words
    // an item.
    struct AsciiTables {
        Ascii128 category[std::size(CategoryNames)];
        Ascii128 word;
        Ascii128 space;
        // the scripts ASCII holds (Common and Latin), each with its members
        uint16_t script[4] = {};
        Ascii128 script_members[4];
        size_t scripts = 0;
    };

    constexpr AsciiTables ascii_tables() noexcept {
        AsciiTables t;
        for (char32_t c = 0; c < 128; ++c) {
            const size_t w = c >> 6;
            const uint64_t bit = uint64_t(1) << (c & 63);
            t.category[size_t(category_of_fn(c))].w[w] |= bit;
            if (is_word_point(c)) {
                t.word.w[w] |= bit;
            }
            if (unicode::is_space(c)) {
                t.space.w[w] |= bit;
            }
            const uint16_t s = uint16_t(script_of_fn(c));
            size_t k = 0;
            while (k < t.scripts && t.script[k] != s) {
                ++k;
            }
            if (k == t.scripts) {
                if (k == std::size(t.script)) {
                    t.scripts = std::size(t.script) + 1;   // refused below: more scripts than room
                    return t;
                }
                t.script[t.scripts++] = s;
            }
            t.script_members[k].w[w] |= bit;
        }
        return t;
    }

    inline constexpr AsciiTables AsciiOf = ascii_tables();
    static_assert(AsciiOf.scripts <= std::size(AsciiOf.script), "ASCII holds more scripts than AsciiTables has room for");

    // The code points first..last of ASCII (last at most 127)
    constexpr Ascii128 ascii_between(uint32_t first, uint32_t last) noexcept {
        Ascii128 r;
        for (uint32_t w = 0; w < 2; ++w) {
            const uint32_t from = first > 64 * w ? first : 64 * w;
            const uint32_t to = last < 64 * w + 63 ? last : 64 * w + 63;
            if (from <= to) {
                const uint32_t n = to - from + 1;
                r.w[w] = (n == 64 ? ~uint64_t(0) : (uint64_t(1) << n) - 1) << (from - 64 * w);
            }
        }
        return r;
    }

    // The ASCII letters of the second word: A..Z at its bits 1..26, a..z
    // at 33..58
    inline constexpr uint64_t AsciiUpperBits = uint64_t(0x7FFFFFE);

    // The ASCII code points the item holds, its own negation included,
    // under the fold when `fold`: what slow_holds asks of it below, a code
    // point at a time, for all 128 at once. Under the fold an ASCII c is in
    // it when c is, or its other case, or (k, K) the Kelvin sign, or (s, S)
    // the long s — the partners fold_partners gives an ASCII code point —
    // all asked of the item without its negation, which is applied last
    // (the complement of the closure, as slow_holds has it). Checked
    // against slow_holds for every item kind, both flags and both
    // negations (Regex_Tests.SealedClassesAnswerAsTheItemsDo).
    constexpr Ascii128 item_ascii(const ClassItem& it, bool fold) noexcept {
        Ascii128 m;
        switch (it.kind) {
        case ClassKind::range:
            if (it.lo < 128) {
                m = ascii_between(it.lo, it.hi < 127 ? it.hi : 127);
            }
            break;
        case ClassKind::categories:
            for (uint32_t k = it.categories; k; k &= k - 1) {
                m.add(AsciiOf.category[size_t(std::countr_zero(k))]);
            }
            break;
        case ClassKind::script:
            for (size_t k = 0; k < AsciiOf.scripts; ++k) {
                if (AsciiOf.script[k] == it.script) {
                    m = AsciiOf.script_members[k];
                }
            }
            break;
        case ClassKind::word:
            m = AsciiOf.word;
            break;
        case ClassKind::space:
            m = AsciiOf.space;
            break;
        }
        if (fold) {
            const uint64_t upper = m.w[1] & AsciiUpperBits;
            const uint64_t lower = (m.w[1] >> 32) & AsciiUpperBits;
            m.w[1] |= (upper << 32) | lower;
            if (item_holds(it, 0x212A) != it.negate) {   // the Kelvin sign: k and K
                m.w[1] |= (uint64_t(1) << ('K' - 64)) | (uint64_t(1) << ('k' - 64));
            }
            if (item_holds(it, 0x017F) != it.negate) {   // the long s: s and S
                m.w[1] |= (uint64_t(1) << ('S' - 64)) | (uint64_t(1) << ('s' - 64));
            }
        }
        if (it.negate) {
            m.flip();
        }
        return m;
    }

    // Whether c is in a class of these items, asked of the items one by
    // one (CharClass::slow_holds below, which says how); over the items
    // wherever they lie, the class's own while the pattern compiles and the
    // compiled program's block (KeptClass, regex_program.h) after it
    constexpr bool items_hold(const ClassItem* items, size_t count, bool negated, bool fold, char32_t c) noexcept {
        char32_t others[4] = {};
        size_t n = fold ? fold_partners(c, others) : 0;
        for (size_t at = 0; at < count; ++at) {
            const ClassItem& it = items[at];
            bool in = item_holds(it, c) != it.negate;
            for (size_t k = 0; k < n; ++k) {
                in |= item_holds(it, others[k]) != it.negate;
            }
            if (in != it.negate) {
                return !negated;
            }
        }
        return negated;
    }

    struct CharClass {
        std::vector<ClassItem> items;
        bool negated = false;    // the '^' of [^...]
        bool fold = false;       // under (?i): the other case of c is asked too
        uint64_t ascii[2] = {};  // the finished answer for 0..127, negation and folding included

        // Whether c is in the class, before the bitmap is built (the
        // bitmap is built out of this). Under (?i), c is in it when c or
        // anything equal_fold makes it equal to is, the way a literal
        // under (?i) matches. An item negated by itself (\P{...}, \D, \W,
        // \S) is the complement of its closure, as RE2 builds it: the item
        // without its negation asked of c and its partners, then negated.
        // The closure of the complement let (?i)\P{ASCII} match k through
        // the Kelvin sign and (?i)\P{Lu} match a (the review of
        // 2026-10-10).
        constexpr bool slow_holds(char32_t c) const noexcept {
            return items_hold(items.data(), items.size(), negated, fold, c);
        }

        // The bitmap built out of the items, a few words each (item_ascii);
        // its work, an item a step and the class one
        constexpr size_t seal() noexcept {
            Ascii128 in;
            for (const auto& it : items) {
                in.add(item_ascii(it, fold));
            }
            if (negated) {
                in.flip();
            }
            ascii[0] = in.w[0];
            ascii[1] = in.w[1];
            return 1 + items.size();
        }

        // Whether nothing above U+007F asks for the items: ranges of ASCII
        // alone, none negated by itself, and no fold (which reaches out of
        // ASCII). Such a class is its bitmap and `negated` above it, and is
        // kept without its items ([^\n\r], I-Regexp's '.', [a-z0-9_]);
        // slow_holds of none answers `negated`, as the items did
        constexpr bool ascii_only() const noexcept {
            if (fold) {
                return false;
            }
            for (const auto& it : items) {
                if (it.kind != ClassKind::range || it.hi >= 128 || it.negate) {
                    return false;
                }
            }
            return true;
        }

        // The memory it holds: itself and its items' room
        constexpr size_t bytes() const noexcept {
            return sizeof(CharClass) + items.capacity() * sizeof(ClassItem);
        }

        SGCL_INLINE_HOT constexpr bool holds(char32_t c) const noexcept {
            if (c < 128) {
                return (ascii[c >> 6] >> (c & 63)) & 1;
            }
            return slow_holds(c);
        }

        // Whether anything above U+007F can be in it. A pattern of plain
        // ASCII — which most are — then needs no byte above the bitmap
        // looked at when the engine decides where a match could begin.
        constexpr bool may_hold_non_ascii() const noexcept {
            if (negated || fold) {
                // folding reaches out of ASCII: [a-z] under (?i) holds
                // the Kelvin sign, whose lower case is 'k'
                return true;
            }
            for (const auto& it : items) {
                if (it.kind != ClassKind::range || it.hi >= 128 || it.negate) {
                    return true;
                }
            }
            return false;
        }
    };

    //--------------------------------------------------------------------
    // The tree. A node holds its children by index into one arena, so the
    // whole tree is two vectors and copying it is copying them.
    enum class NodeKind : uint8_t {
        empty,
        literal,
        any,          // '.'
        klass,
        concat,
        alternate,
        repeat,
        capture,
        assertion,
    };

    enum class AssertionKind : uint8_t {
        begin_text,   // \A, and ^ without (?m)
        end_text,     // \z, and $ without (?m)
        begin_line,   // ^ under (?m)
        end_line,     // $ under (?m)
        word,         // \b
        not_word,     // \B
    };

    inline constexpr uint32_t Unbounded = uint32_t(-1);
    inline constexpr uint32_t NoNode = uint32_t(-1);

    struct Node {
        NodeKind kind = NodeKind::empty;
        bool fold = false;         // literal: compared by simple case folding
        bool greedy = true;        // repeat
        bool newline = false;      // any: whether '.' takes a line feed too
        AssertionKind assertion = AssertionKind::begin_text;
        char32_t literal = 0;
        uint32_t index = 0;        // klass: its place among the classes; capture: its number, 1 upwards
        uint32_t min = 0;
        uint32_t max = 0;
        // the children: count of them from first on in RegexTree::kids (a
        // std::vector a node was 24 bytes and a block of its own, and the
        // tree some 120 bytes a byte of the pattern: close-txt, the regex
        // fuzzing of 2026-10-14)
        uint32_t first = 0, count = 0;
    };
    static_assert(sizeof(Node) == 32, "a node of the tree is 32 bytes");

    // A name is kept as where it stands in the pattern rather than as a
    // copy of it: a compiled regex holds the pattern's text anyway, and a
    // std::string_view into a managed string would be a piece of text
    // with no claim on the object it lives in, which is the one thing
    // this library's types exist not to be.
    struct GroupName {
        uint32_t at = 0;
        uint32_t size = 0;
        uint32_t group = 0;
    };

    // The three flags, as a pattern may turn them on and off inside
    // itself: (?i), (?-i), (?ims), (?i:...). Nothing of this reaches the
    // matcher — a flag is spent where the program is built, on which
    // instruction is written, and never read again while the text is
    // walked.
    struct RegexFlags {
        bool fold = false;        // i: without regard to case
        bool multiline = false;   // m: ^ and $ are the edges of a line
        bool dot_all = false;     // s: '.' takes a line feed too
    };

    struct RegexTree {
        std::vector<Node> nodes;
        std::vector<uint32_t> kids;   // the nodes' children, each node's in a run

        constexpr std::span<const uint32_t> kids_of(const Node& n) const noexcept {
            return std::span<const uint32_t>(kids.data() + n.first, n.count);
        }

        constexpr uint32_t kid(const Node& n, size_t k = 0) const noexcept {
            return kids[n.first + k];
        }

        std::vector<CharClass> classes;
        std::vector<GroupName> names;
        uint32_t root = NoNode;
        uint32_t groups = 0;
    };

    // The net under the parser's recursion where the program runs (DESIGN
    // 546, 1622): whether the stack the thread has left is under the
    // library's reserve (src/core/detail/stack_guard.h, which no public
    // header reaches, hence a call). A level of the descent takes about
    // 350 B of the stack optimized, about 420 B without optimisation and
    // several times that under a sanitizer, and the reserve is larger in
    // those builds, so MaxRegexDepth alone does not keep 200 levels inside
    // a small stack in every build: past the reserve the
    // parse refuses as it does past MaxRegexDepth (too_deep_for_stack).
    // Never asked where the pattern is read as a constant.
    SGCL_API bool regex_stack_low() noexcept;

    // A literal pattern, read where the program was compiled and read again
    // where it runs, refused there by the net: no error can come out of a
    // literal's constructor, so the process ends with the reason
    [[noreturn]] SGCL_API SGCL_COLD void regex_literal_past_stack() noexcept;

    // The parser. One pass, recursive descent, no allocation per
    // character, and every path out of it is a value: nothing here throws,
    // which is what lets the whole of it run where the program is
    // compiled. The descent is bounded by MaxRegexDepth and, where the
    // program runs, by the stack left (regex_stack_low).
    class RegexParser {
    public:
        SGCL_INLINE_HOT constexpr explicit RegexParser(std::string_view pattern) noexcept
        : _text(pattern) {
        }

        constexpr RegexFaultAt parse(RegexTree& out) noexcept {
            // the nodes a pattern can make, taken once: an atom or a
            // quantifier a byte, a capture, an alternation and an empty or
            // a concatenated branch for each group, and the top's two, so
            // the size and twice the groups and 2 (a '|' adds a branch and
            // takes a byte). No growth of the array by doubling, whose old
            // and new blocks were three nodes a node at the last one. A
            // class is one node however long, and an escape one for two
            // bytes or more, so their bytes after the first are left out:
            // [^\n\r], which is how I-Regexp's '.' comes here, reserved
            // seven nodes (224 bytes) for one (fix-regex-class-memory). A
            // count that came out short only grows the array.
            size_t groups = 0;
            size_t atoms = 0;
            bool in_class = false;
            for (size_t i = 0; i < _text.size(); ++i) {
                const char c = _text[i];
                if (c == '\\') {
                    atoms += !in_class;
                    ++i;   // the escaped byte goes with it, and the braces of \p{..} and \x{..}
                    if (i + 1 < _text.size() && _text[i + 1] == '{'
                        && (_text[i] == 'p' || _text[i] == 'P' || _text[i] == 'x')) {
                        const size_t close = _text.find('}', i + 1);
                        i = close == std::string_view::npos ? _text.size() : close;
                    }
                } else if (in_class) {
                    in_class = c != ']';
                } else {
                    ++atoms;
                    groups += c == '(';
                    in_class = c == '[';
                }
            }
            _nodes.reserve(atoms + 2 * groups + 2);
            RegexFlags flags;
            uint32_t root = _alternate(flags, 0);
            if (_bad()) {
                return {_fault, _fault_at};
            }
            if (_at < _text.size()) {
                // the only way out of _alternate with text left
                return _fail(RegexFault::unopened_group, _at);
            }
            out.nodes = std::move(_nodes);
            out.kids = std::move(_kids);
            out.classes = std::move(_classes);
            out.names = std::move(_names);
            out.root = root;
            out.groups = _groups;
            return {};
        }

        // The work of sealing the classes, a step an item and one a class
        // (CharClass::seal): each distinct class is sealed once
        SGCL_INLINE_HOT constexpr size_t steps() const noexcept {
            return _steps;
        }

    private:
        SGCL_INLINE_HOT constexpr bool _bad() const noexcept {
            return _fault != RegexFault::none;
        }

        constexpr RegexFaultAt _fail(RegexFault f, size_t at) noexcept {
            if (!_bad()) {
                _fault = f;
                _fault_at = at;
            }
            return {_fault, _fault_at};
        }

        // A node of the pieces of _pieces from base up, as its children
        // (their run in _kids), the run then let go of
        constexpr uint32_t _gather(NodeKind kind, size_t base) noexcept {
            Node n;
            n.kind = kind;
            n.first = uint32_t(_kids.size());
            n.count = uint32_t(_pieces.size() - base);
            _kids.insert(_kids.end(), _pieces.begin() + std::ptrdiff_t(base), _pieces.end());
            _pieces.resize(base);
            return _add(std::move(n));
        }

        constexpr void _child(Node& n, uint32_t kid) noexcept {
            n.first = uint32_t(_kids.size());
            n.count = 1;
            _kids.push_back(kid);
        }

        SGCL_INLINE_HOT constexpr uint32_t _add(Node n) noexcept {
            _nodes.push_back(std::move(n));
            return uint32_t(_nodes.size() - 1);
        }

        SGCL_INLINE_HOT constexpr bool _more() const noexcept {
            return _at < _text.size();
        }

        SGCL_INLINE_HOT constexpr char _peek(size_t ahead = 0) const noexcept {
            return _at + ahead < _text.size() ? _text[_at + ahead] : '\0';
        }

        SGCL_INLINE_HOT constexpr bool _take(char c) noexcept {
            if (_peek() == c) {
                ++_at;
                return true;
            }
            return false;
        }

        // The descent, a level a group: _alternate, _concat and _group,
        // three frames, each as small as it can be (DESIGN 1622: the net
        // keeps the library's reserve below the deepest level, and 200
        // levels fit a thread of 128 KB beside it in an optimized build).
        // A level's branches and pieces stand in _pieces, its run from the
        // level's base up, not in a vector of its own; an atom that is no
        // group and the quantifiers after an atom are read by calls the
        // descent's frames do not hold.

        // a|b|c. The flags are the group's own and are shared by every
        // branch: (?i) in one of them holds for the ones after it, which
        // is what a flag set inside a group means everywhere else.
        constexpr uint32_t _alternate(RegexFlags& flags, size_t depth) noexcept {
            if (depth > MaxRegexDepth) {
                _fail(RegexFault::too_deep, _at);
                return NoNode;
            }
            if (!std::is_constant_evaluated() && regex_stack_low()) {
                _fail(RegexFault::too_deep_for_stack, _at);
                return NoNode;
            }
            const size_t base = _pieces.size();
            uint32_t branch = _concat(flags, depth);
            while (!_bad() && _take('|')) {
                _pieces.push_back(branch);
                branch = _concat(flags, depth);
            }
            if (_bad()) {
                return NoNode;
            }
            if (_pieces.size() == base) {
                return branch;
            }
            _pieces.push_back(branch);
            return _gather(NodeKind::alternate, base);
        }

        constexpr uint32_t _concat(RegexFlags& flags, size_t depth) noexcept {
            const size_t base = _pieces.size();
            while (!_bad() && _more() && _peek() != '|' && _peek() != ')') {
                uint32_t part = _peek() == '(' ? _group(flags, depth) : _atom(flags);
                if (_bad()) {
                    return NoNode;
                }
                if (part == NoNode) {
                    continue;   // a flag-setting group: (?i) is not an atom
                }
                if (_quantifier_next()) {
                    part = _repeat(part);
                    if (_bad()) {
                        return NoNode;
                    }
                }
                _pieces.push_back(part);
            }
            if (_bad()) {
                return NoNode;
            }
            const size_t n = _pieces.size() - base;
            if (n == 0) {
                return _add(Node{});
            }
            if (n == 1) {
                const uint32_t part = _pieces.back();
                _pieces.pop_back();
                return part;
            }
            return _gather(NodeKind::concat, base);
        }

        // Whether a quantifier may follow: a '{' only perhaps (_counted
        // decides)
        SGCL_INLINE_HOT constexpr bool _quantifier_next() const noexcept {
            const char c = _peek();
            return c == '*' || c == '+' || c == '?' || c == '{';
        }

        // The quantifier after an atom. A second quantifier on the same
        // atom is refused rather than read: a*+ is a possessive star in
        // Perl and a repeated one here, and guessing which the writer meant
        // would be worse than saying so. Out of the descent's frames
        SGCL_NOINLINE constexpr uint32_t _repeat(uint32_t atom) noexcept {
            bool quantified = false;
            while (_more()) {
                uint32_t min = 0;
                uint32_t max = 0;
                char c = _peek();
                size_t mark = _at;
                if (c == '*') {
                    ++_at;
                    min = 0;
                    max = Unbounded;
                } else if (c == '+') {
                    ++_at;
                    min = 1;
                    max = Unbounded;
                } else if (c == '?') {
                    ++_at;
                    min = 0;
                    max = 1;
                } else if (c == '{' && _counted(min, max)) {
                    // _counted has moved past it, or left _at alone and
                    // said no, in which case '{' is an ordinary character
                    if (_bad()) {
                        return NoNode;
                    }
                } else {
                    break;
                }
                if (quantified) {
                    _fail(RegexFault::double_repeat, mark);
                    return NoNode;
                }
                if (_nodes[atom].kind == NodeKind::assertion) {
                    // ^* is not a repetition of anything a text has
                    _fail(RegexFault::nothing_to_repeat, mark);
                    return NoNode;
                }
                quantified = true;
                Node n;
                n.kind = NodeKind::repeat;
                n.min = min;
                n.max = max;
                n.greedy = true;
                if (_peek() == '?') {
                    ++_at;
                    n.greedy = false;
                } else if (_peek() == '+') {
                    _fail(RegexFault::possessive, _at);
                    return NoNode;
                }
                _child(n, atom);
                atom = _add(std::move(n));
            }
            return atom;
        }

        // {n}, {n,}, {n,m}. Anything else leaves _at where it was and
        // says no, so that a '{' nobody meant as a count is a character:
        // "a{b}" is three of them, as it is in RE2 and in Python.
        constexpr bool _counted(uint32_t& min, uint32_t& max) noexcept {
            size_t save = _at;
            size_t at = _at + 1;
            auto number = [&](uint32_t& out) {
                size_t digits = 0;
                uint64_t v = 0;
                while (at < _text.size() && _text[at] >= '0' && _text[at] <= '9') {
                    v = v * 10 + uint64_t(_text[at] - '0');
                    if (v > MaxRegexRepeat + 1) {
                        v = MaxRegexRepeat + 1;   // held down, so that {99999999999} does not wrap
                    }
                    ++at;
                    ++digits;
                }
                out = uint32_t(v);
                return digits != 0;
            };
            if (!number(min)) {
                return false;
            }
            if (at < _text.size() && _text[at] == ',') {
                ++at;
                if (at < _text.size() && _text[at] == '}') {
                    max = Unbounded;
                } else if (!number(max)) {
                    return false;
                }
            } else {
                max = min;
            }
            if (at >= _text.size() || _text[at] != '}') {
                return false;
            }
            _at = at + 1;
            if (min > MaxRegexRepeat || (max != Unbounded && max > MaxRegexRepeat)) {
                _fail(RegexFault::repeat_too_large, save);
            } else if (max != Unbounded && max < min) {
                _fail(RegexFault::reversed_repeat, save);
            }
            return true;
        }

        // An atom that is no group (_concat reads a '(' by _group). Out of
        // the descent's frames
        SGCL_NOINLINE constexpr uint32_t _atom(RegexFlags& flags) noexcept {
            size_t mark = _at;
            char c = _peek();
            if (c == ')') {
                _fail(RegexFault::unopened_group, mark);
                return NoNode;
            }
            if (c == '[') {
                return _class(flags);
            }
            if (c == '*' || c == '+' || c == '?') {
                _fail(RegexFault::nothing_to_repeat, mark);
                return NoNode;
            }
            if (c == '{') {
                uint32_t min = 0, max = 0;
                size_t save = _at;
                if (_counted(min, max)) {
                    _at = save;
                    _fail(RegexFault::nothing_to_repeat, mark);
                    return NoNode;
                }
                _at = save;
            }
            if (c == '.') {
                ++_at;
                Node n;
                n.kind = NodeKind::any;
                n.newline = flags.dot_all;
                return _add(std::move(n));
            }
            if (c == '^') {
                ++_at;
                Node n;
                n.kind = NodeKind::assertion;
                n.assertion = flags.multiline ? AssertionKind::begin_line : AssertionKind::begin_text;
                return _add(std::move(n));
            }
            if (c == '$') {
                ++_at;
                Node n;
                n.kind = NodeKind::assertion;
                n.assertion = flags.multiline ? AssertionKind::end_line : AssertionKind::end_text;
                return _add(std::move(n));
            }
            if (c == '\\') {
                return _escape(flags, false);
            }
            auto [value, width] = utf8::decode(_text, _at);
            _at += width;
            Node n;
            n.kind = NodeKind::literal;
            n.literal = value;
            n.fold = flags.fold;
            return _add(std::move(n));
        }

        //----------------------------------------------------------------
        // ( ... ) and everything that begins (? . The group's head is read
        // by _group_head, out of the descent's frames, which then hold the
        // place of the '(', the group's flags and its number alone
        constexpr uint32_t _group(RegexFlags& flags, size_t depth) noexcept {
            const size_t open = _at;
            RegexFlags inner = flags;
            uint32_t number = 0;
            if (!_group_head(flags, inner, number)) {
                return NoNode;   // refused, or (?i): no group, only a setting
            }
            uint32_t body = _alternate(inner, depth + 1);
            if (_bad()) {
                return NoNode;
            }
            if (!_take(')')) {
                _fail(RegexFault::unclosed_group, open);
                return NoNode;
            }
            if (!number) {
                return body;
            }
            Node n;
            n.kind = NodeKind::capture;
            n.index = number;
            _child(n, body);
            return _add(std::move(n));
        }

        // The head of a group, from its '(' to its body: the flags the body
        // is read under in `inner`, and the number of a group that captures
        // in `number` (left 0 for one that does not). False: refused, or
        // (?i), which sets `flags` and is no group at all
        SGCL_NOINLINE constexpr bool _group_head(RegexFlags& flags, RegexFlags& inner, uint32_t& number) noexcept {
            size_t open = _at;
            ++_at;   // '('
            bool capturing = true;
            uint32_t name_at = 0;
            uint32_t name_size = 0;
            if (_take('?')) {
                char c = _peek();
                if (c == ':') {
                    ++_at;
                    capturing = false;
                } else if (c == '=' || c == '!') {
                    _fail(RegexFault::lookaround, open);
                    return false;
                } else if (c == '>') {
                    _fail(RegexFault::atomic_group, open);
                    return false;
                } else if (c == '(') {
                    _fail(RegexFault::conditional, open);
                    return false;
                } else if (c == '<' || c == 'P') {
                    // (?<name>...) and Python's (?P<name>...) are the
                    // same thing; (?<= and (?<! are a lookbehind, and
                    // (?P= a backreference
                    size_t angle = _at + (c == 'P' ? 1 : 0);
                    if (c == 'P' && _peek(1) != '<') {
                        _fail(_peek(1) == '=' ? RegexFault::backreference : RegexFault::unknown_escape, open);
                        return false;
                    }
                    char after = angle + 1 < _text.size() ? _text[angle + 1] : '\0';
                    if (after == '=' || after == '!') {
                        _fail(RegexFault::lookaround, open);
                        return false;
                    }
                    _at = angle + 1;
                    if (!_group_name(name_at, name_size)) {
                        return false;
                    }
                } else if (c == 'i' || c == 'm' || c == 's' || c == '-') {
                    if (!_flag_letters(inner)) {
                        return false;
                    }
                    if (_take(')')) {
                        // (?i) — no group at all, only a setting that
                        // holds to the end of the one it stands in
                        flags = inner;
                        return false;
                    }
                    if (!_take(':')) {
                        _fail(RegexFault::bad_flag, _at);
                        return false;
                    }
                    capturing = false;
                } else {
                    _fail(RegexFault::bad_flag, _at);
                    return false;
                }
            }
            if (capturing) {
                if (_groups >= MaxRegexGroups) {
                    _fail(RegexFault::too_many_groups, open);
                    return false;
                }
                number = ++_groups;
                if (name_size) {
                    std::string_view name = _text.substr(name_at, name_size);
                    for (const auto& g : _names) {
                        if (_text.substr(g.at, g.size) == name) {
                            _fail(RegexFault::duplicate_group_name, open);
                            return false;
                        }
                    }
                    _names.push_back(GroupName{name_at, name_size, number});
                }
            }
            return true;
        }

        // The name of (?<name>...), the '<' already passed
        constexpr bool _group_name(uint32_t& at, uint32_t& size) noexcept {
            size_t from = _at;
            while (_more() && _peek() != '>') {
                ++_at;
            }
            if (!_more()) {
                _fail(RegexFault::bad_group_name, from);
                return false;
            }
            std::string_view name = _text.substr(from, _at - from);
            ++_at;   // '>'
            if (name.empty() || !_name_start(name[0])) {
                _fail(RegexFault::bad_group_name, from);
                return false;
            }
            for (char c : name) {
                if (!_name_start(c) && !(c >= '0' && c <= '9')) {
                    _fail(RegexFault::bad_group_name, from);
                    return false;
                }
            }
            at = uint32_t(from);
            size = uint32_t(name.size());
            return true;
        }

        SGCL_INLINE_HOT static constexpr bool _name_start(char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        }

        constexpr bool _flag_letters(RegexFlags& flags) noexcept {
            bool on = true;
            bool any = false;
            while (_more()) {
                char c = _peek();
                if (c == '-') {
                    if (!on) {
                        _fail(RegexFault::bad_flag, _at);
                        return false;
                    }
                    on = false;
                    ++_at;
                    any = false;
                    continue;
                }
                if (c == 'i') {
                    flags.fold = on;
                } else if (c == 'm') {
                    flags.multiline = on;
                } else if (c == 's') {
                    flags.dot_all = on;
                } else {
                    break;
                }
                any = true;
                ++_at;
            }
            if (!any) {
                _fail(RegexFault::bad_flag, _at);
                return false;
            }
            return true;
        }

        //----------------------------------------------------------------
        // [ ... ]
        constexpr uint32_t _class(RegexFlags& flags) noexcept {
            size_t open = _at;
            ++_at;   // '['
            CharClass& cc = _scratch;
            cc.items.clear();
            cc.fold = flags.fold;
            cc.negated = _take('^');
            while (true) {
                if (!_more()) {
                    _fail(RegexFault::unclosed_class, open);
                    return NoNode;
                }
                if (_peek() == ']') {
                    ++_at;
                    break;
                }
                char32_t lo = 0;
                bool single = true;
                if (_peek() == '\\') {
                    if (!_class_escape(cc, lo, single)) {
                        return NoNode;
                    }
                } else {
                    auto [value, width] = utf8::decode(_text, _at);
                    _at += width;
                    lo = value;
                }
                if (!single) {
                    continue;   // \d and its kind: a whole item, not the end of a range
                }
                // a-z, but a trailing '-' before the ']' is a character
                if (_peek() == '-' && _peek(1) != ']' && _at + 1 < _text.size()) {
                    size_t dash = _at;
                    ++_at;
                    char32_t hi = 0;
                    bool hi_single = true;
                    if (_peek() == '\\') {
                        CharClass scratch;
                        if (!_class_escape(scratch, hi, hi_single)) {
                            return NoNode;
                        }
                        if (!hi_single) {
                            // [a-\d] asks for a range ending in a class
                            _fail(RegexFault::bad_class_range, dash);
                            return NoNode;
                        }
                    } else {
                        auto [value, width] = utf8::decode(_text, _at);
                        _at += width;
                        hi = value;
                    }
                    if (hi < lo) {
                        _fail(RegexFault::bad_class_range, dash);
                        return NoNode;
                    }
                    ClassItem it;
                    it.kind = ClassKind::range;
                    it.lo = lo;
                    it.hi = hi;
                    cc.items.push_back(it);
                    continue;
                }
                ClassItem it;
                it.kind = ClassKind::range;
                it.lo = lo;
                it.hi = lo;
                cc.items.push_back(it);
            }
            if (cc.items.empty()) {
                _fail(RegexFault::empty_class, open);
                return NoNode;
            }
            return _klass(open, flags.fold);
        }

        // The class just read into _scratch, from `open` to here, as a
        // node: the class kept before when its text and its fold are the
        // same (fix-regex-class-memory). A class is what its text says
        // under the fold, nothing else of the flags reaches it, so the same
        // text is the same class; a class was kept and sealed once for
        // every time it was written, about 500 bytes and 750 ns for each
        // '.' of I-Regexp ([^\n\r]) where an instruction is 16 bytes. Two
        // texts of one class ([ab], [ba]) are two classes: each costs bytes
        // of the pattern, so what they hold stays linear in it.
        constexpr uint32_t _klass(size_t open, bool fold) noexcept {
            const std::string_view text = _text.substr(open, _at - open);
            uint32_t index = _find_class(text, fold);
            if (index == NoNode) {
                index = _keep_class(open, fold);
            }
            Node n;
            n.kind = NodeKind::klass;
            n.index = index;
            return _add(std::move(n));
        }

        // The classes looked for by a scan while they are few, by a table
        // past them
        static constexpr size_t ClassScan = 8;

        // Where a class's text is, under which fold
        struct ClassText {
            uint32_t at = 0;
            uint32_t size = 0;
            bool fold = false;
        };

        // The text's hash: keyed where the program runs (hash_bytes, the
        // per-process key: the pattern may come from outside, and an
        // unkeyed hash lets its classes be chosen to share a slot), FNV-1a
        // where it is compiled (a literal, the programmer's own)
        static constexpr size_t _class_hash(std::string_view text, bool fold) noexcept {
            uint64_t h = 0;
            if (std::is_constant_evaluated()) {
                h = 0xCBF29CE484222325ull;
                for (char c : text) {
                    h = (h ^ uint8_t(c)) * 0x100000001B3ull;
                }
            } else {
                h = ::sgcl::detail::hash_bytes(text.data(), text.size());
            }
            return size_t(h ^ (fold ? 0x9E3779B97F4A7C15ull : 0));
        }

        SGCL_INLINE_HOT constexpr bool _same_class(uint32_t k, std::string_view text, bool fold) const noexcept {
            const ClassText& t = _class_texts[k];
            return t.fold == fold && _text.substr(t.at, t.size) == text;
        }

        constexpr uint32_t _find_class(std::string_view text, bool fold) const noexcept {
            if (_class_slots.empty()) {
                for (uint32_t k = 0; k < _class_texts.size(); ++k) {
                    if (_same_class(k, text, fold)) {
                        return k;
                    }
                }
                return NoNode;
            }
            const size_t mask = _class_slots.size() - 1;
            for (size_t s = _class_hash(text, fold) & mask; _class_slots[s]; s = (s + 1) & mask) {
                if (_same_class(_class_slots[s] - 1, text, fold)) {
                    return _class_slots[s] - 1;
                }
            }
            return NoNode;
        }

        // _scratch sealed and kept: its items moved out, or dropped where
        // the bitmap answers for them (CharClass::ascii_only)
        constexpr uint32_t _keep_class(size_t open, bool fold) noexcept {
            _steps += _scratch.seal();
            CharClass kept;
            kept.negated = _scratch.negated;
            kept.fold = _scratch.fold;
            kept.ascii[0] = _scratch.ascii[0];
            kept.ascii[1] = _scratch.ascii[1];
            if (_scratch.ascii_only()) {
                _scratch.items.clear();      // its room kept for the next class
            } else {
                kept.items = std::move(_scratch.items);
                kept.items.shrink_to_fit();  // kept as long as the regex: no room past its items
                _scratch.items = {};
            }
            _classes.push_back(std::move(kept));
            _class_texts.push_back(ClassText{uint32_t(open), uint32_t(_at - open), fold});
            const uint32_t index = uint32_t(_classes.size() - 1);
            if (_classes.size() > ClassScan) {
                if (2 * _classes.size() > _class_slots.size()) {
                    // at most half full: twice the slots, every class placed again
                    _class_slots.assign(_class_slots.empty() ? 4 * ClassScan : 2 * _class_slots.size(), 0);
                    for (uint32_t k = 0; k < _classes.size(); ++k) {
                        _place_class(k);
                    }
                } else {
                    _place_class(index);
                }
            }
            return index;
        }

        constexpr void _place_class(uint32_t k) noexcept {
            const ClassText& t = _class_texts[k];
            const size_t mask = _class_slots.size() - 1;
            size_t s = _class_hash(_text.substr(t.at, t.size), t.fold) & mask;
            while (_class_slots[s]) {
                s = (s + 1) & mask;
            }
            _class_slots[s] = k + 1;
        }

        // An escape inside a class. Either one character (single stays
        // true and comes back in `value`) or a whole item pushed into cc.
        constexpr bool _class_escape(CharClass& cc, char32_t& value, bool& single) noexcept {
            size_t mark = _at;
            ++_at;   // '\'
            if (!_more()) {
                _fail(RegexFault::trailing_backslash, mark);
                return false;
            }
            char c = _peek();
            if (c == 'b' || c == 'B') {
                _fail(RegexFault::boundary_in_class, mark);
                return false;
            }
            ClassItem it;
            if (_shorthand(it)) {
                cc.items.push_back(it);
                single = false;
                return true;
            }
            if (_bad()) {
                return false;
            }
            return _char_escape(value);
        }

        //----------------------------------------------------------------
        // \ outside a class
        constexpr uint32_t _escape(RegexFlags& flags, bool) noexcept {
            size_t mark = _at;
            ++_at;   // '\'
            if (!_more()) {
                _fail(RegexFault::trailing_backslash, mark);
                return NoNode;
            }
            char c = _peek();
            if (c == 'b' || c == 'B') {
                ++_at;
                Node n;
                n.kind = NodeKind::assertion;
                n.assertion = c == 'b' ? AssertionKind::word : AssertionKind::not_word;
                return _add(std::move(n));
            }
            if (c == 'A' || c == 'z') {
                ++_at;
                Node n;
                n.kind = NodeKind::assertion;
                n.assertion = c == 'A' ? AssertionKind::begin_text : AssertionKind::end_text;
                return _add(std::move(n));
            }
            if (c >= '1' && c <= '9') {
                _fail(RegexFault::backreference, mark);
                return NoNode;
            }
            if (c == 'k' || c == 'g') {
                // \k<name> and \g{n}: a backreference under another name
                _fail(RegexFault::backreference, mark);
                return NoNode;
            }
            ClassItem it;
            if (_shorthand(it)) {
                _scratch.items.clear();
                _scratch.fold = flags.fold;
                _scratch.negated = false;
                _scratch.items.push_back(it);
                return _klass(mark, flags.fold);
            }
            if (_bad()) {
                return NoNode;
            }
            char32_t value = 0;
            if (!_char_escape(value)) {
                return NoNode;
            }
            Node n;
            n.kind = NodeKind::literal;
            n.literal = value;
            n.fold = flags.fold;
            return _add(std::move(n));
        }

        // \d \D \w \W \s \S \p{...} \P{...}: the escapes that stand for a
        // class rather than a character. The '\' is already past; the
        // letter is only taken when it is one of these.
        constexpr bool _shorthand(ClassItem& out) noexcept {
            char c = _peek();
            if (c == 'd' || c == 'D') {
                ++_at;
                out.kind = ClassKind::categories;
                out.categories = uint32_t(1) << uint32_t(category::decimal_number);
                out.negate = c == 'D';
                return true;
            }
            if (c == 'w' || c == 'W') {
                ++_at;
                out.kind = ClassKind::word;
                out.negate = c == 'W';
                return true;
            }
            if (c == 's' || c == 'S') {
                ++_at;
                out.kind = ClassKind::space;
                out.negate = c == 'S';
                return true;
            }
            if (c == 'p' || c == 'P') {
                size_t mark = _at;
                ++_at;
                out.negate = c == 'P';
                std::string_view name;
                if (_peek() == '{') {
                    size_t from = ++_at;
                    while (_more() && _peek() != '}') {
                        ++_at;
                    }
                    if (!_more()) {
                        _fail(RegexFault::bad_property, mark);
                        return false;
                    }
                    name = _text.substr(from, _at - from);
                    ++_at;
                } else if (_more() && ((_peek() >= 'A' && _peek() <= 'Z') || (_peek() >= 'a' && _peek() <= 'z'))) {
                    // \pL, the one-letter form
                    name = _text.substr(_at, 1);
                    ++_at;
                } else {
                    _fail(RegexFault::bad_property, mark);
                    return false;
                }
                if (!_property(name, out)) {
                    _fail(RegexFault::unknown_property, mark);
                    return false;
                }
                return true;
            }
            return false;
        }

        // Two letters are a general category, one letter the group of
        // them, "Script=Cyrillic" or "sc=Cyrillic" or a bare script name
        // a script. Names are compared with the case and the separators
        // ignored, so Old_Italic, old-italic and OLDITALIC are one name.
        // The names of UTS #18 RL1.2 besides: a category's long name
        // (Uppercase_Letter, Letter, Punctuation), a script's four-letter
        // code (Latn, Cyrl), and Any, ASCII and Assigned (the audit of
        // 2026-10-09, txt-unicode 18).
        static constexpr bool _property(std::string_view name, ClassItem& out) noexcept {
            size_t eq = name.find('=');
            if (eq != std::string_view::npos) {
                std::string_view key = name.substr(0, eq);
                std::string_view value = name.substr(eq + 1);
                if (_loose_equal(key, "script") || _loose_equal(key, "sc")) {
                    return _script(value, out);
                }
                if (_loose_equal(key, "general_category") || _loose_equal(key, "gc")) {
                    return _category(value, out);
                }
                return false;
            }
            if (_loose_equal(name, "any")) {
                out.kind = ClassKind::categories;          // every code point has a category, Cn included
                out.categories = (uint32_t(1) << std::size(CategoryNames)) - 1;
                return true;
            }
            if (_loose_equal(name, "assigned")) {
                out.kind = ClassKind::categories;          // every category but Cn, which is bit 0
                out.categories = ((uint32_t(1) << std::size(CategoryNames)) - 1) & ~uint32_t(1);
                return true;
            }
            if (_loose_equal(name, "ascii")) {
                out.kind = ClassKind::range;
                out.lo = 0;
                out.hi = 0x7F;
                return true;
            }
            // A bare name is a category where one goes by it and a script
            // otherwise. The two sets do not meet: no category's name, short
            // or long, is the name or the code of a script.
            return _category(name, out) || _script(name, out);
        }

        // The groups of categories by their long names, the other aliases
        // of PropertyValueAliases.txt, and Perl's and PCRE's L& for LC, each
        // as the code it stands for
        struct CategoryAlias {
            std::string_view name;
            std::string_view code;
        };

        static constexpr CategoryAlias CategoryAliases[] = {
            {"letter", "L"}, {"cased_letter", "LC"}, {"mark", "M"}, {"combining_mark", "M"},
            {"number", "N"}, {"punctuation", "P"}, {"punct", "P"}, {"symbol", "S"},
            {"separator", "Z"}, {"other", "C"}, {"cntrl", "Cc"}, {"digit", "Nd"}, {"l&", "LC"},
        };

        static constexpr bool _category(std::string_view name, ClassItem& out) noexcept {
            for (const auto& alias : CategoryAliases) {
                if (_loose_equal(name, alias.name)) {
                    name = alias.code;
                    break;
                }
            }
            // The codes loosely too (UAX #44 LM3): L_, l-u and "L u" are
            // L and Lu; the name without its separators, its first two
            // letters and how many it has
            char code[2] = {};
            size_t letters = 0;
            for (char ch : name) {
                if (ch != '_' && ch != '-' && ch != ' ') {
                    if (letters < 2) {
                        code[letters] = ch;
                    }
                    ++letters;
                }
            }
            if (letters == 1) {
                uint32_t mask = categories_of_group(_upper(code[0]));
                if (!mask) {
                    return false;
                }
                out.kind = ClassKind::categories;
                out.categories = mask;
                return true;
            }
            if (letters == 2 && _upper(code[0]) == 'L' && _upper(code[1]) == 'C') {
                // LC, Cased_Letter: Lu, Ll and Lt
                out.kind = ClassKind::categories;
                out.categories = 0;
                for (size_t i = 0; i < std::size(CategoryNames); ++i) {
                    if (CategoryNames[i] == "Lu" || CategoryNames[i] == "Ll" || CategoryNames[i] == "Lt") {
                        out.categories |= uint32_t(1) << i;
                    }
                }
                return true;
            }
            for (size_t i = 0; i < std::size(CategoryNames); ++i) {
                if ((letters == 2 && _upper(code[0]) == CategoryNames[i][0] && _lower(code[1]) == CategoryNames[i][1])
                    || (letters > 2 && _loose_equal(name, CategoryLongNames[i]))) {
                    out.kind = ClassKind::categories;
                    out.categories = uint32_t(1) << i;
                    return true;
                }
            }
            return false;
        }

        static constexpr bool _script(std::string_view name, ClassItem& out) noexcept {
            for (size_t i = 0; i < std::size(ScriptNames); ++i) {
                if (_loose_equal(name, ScriptNames[i]) || _loose_equal(name, ScriptCodes[i])) {
                    out.kind = ClassKind::script;
                    out.script = uint16_t(i);
                    return true;
                }
            }
            for (const auto& alias : ScriptAliases) {
                if (_loose_equal(name, alias.name)) {
                    out.kind = ClassKind::script;
                    out.script = alias.script;
                    return true;
                }
            }
            return false;
        }

        SGCL_INLINE_HOT static constexpr char _lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }

        SGCL_INLINE_HOT static constexpr char _upper(char c) noexcept {
            return c >= 'a' && c <= 'z' ? char(c - 32) : c;
        }

        // Unicode's own loose matching of a property name: case, the
        // spaces, the hyphens and the underscores do not count
        static constexpr bool _loose_equal(std::string_view a, std::string_view b) noexcept {
            size_t i = 0, j = 0;
            auto skip = [](std::string_view s, size_t& k) {
                while (k < s.size() && (s[k] == '_' || s[k] == '-' || s[k] == ' ')) {
                    ++k;
                }
            };
            while (true) {
                skip(a, i);
                skip(b, j);
                if (i == a.size() || j == b.size()) {
                    return i == a.size() && j == b.size();
                }
                if (_lower(a[i]) != _lower(b[j])) {
                    return false;
                }
                ++i;
                ++j;
            }
        }

        // \n, \x41, \x{1F600}, é, and a punctuation mark standing
        // for itself. The '\' is past and the letter has not been taken.
        constexpr bool _char_escape(char32_t& out) noexcept {
            size_t mark = _at - 1;
            char c = _peek();
            ++_at;
            switch (c) {
            case 'n': out = U'\n'; return true;
            case 'r': out = U'\r'; return true;
            case 't': out = U'\t'; return true;
            case 'f': out = U'\f'; return true;
            case 'v': out = U'\v'; return true;
            case 'a': out = U'\a'; return true;
            case 'e': out = 0x1B; return true;
            case '0': out = 0; return true;
            case 'x': return _hex(2, true, out, mark);
            case 'u': return _hex(4, false, out, mark);
            case 'U': return _hex(8, false, out, mark);
            default: break;
            }
            // Anything that is not a letter or a digit stands for itself,
            // which is the rule that lets \. \\ \[ \{ be written without
            // a table of them; a letter that got this far is an escape
            // nobody defined, and saying so is better than taking it for
            // the letter itself
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
                _fail(RegexFault::unknown_escape, mark);
                return false;
            }
            if (uint8_t(c) >= 0x80) {
                _at = mark + 1;
                auto [value, width] = utf8::decode(_text, _at);
                _at += width;
                out = value;
                return true;
            }
            out = char32_t(uint8_t(c));
            return true;
        }

        // Exactly n hexadecimal digits, or, where braces are allowed
        // (\x{...}), as many as stand between them
        constexpr bool _hex(size_t n, bool braces, char32_t& out, size_t mark) noexcept {
            uint64_t v = 0;
            size_t digits = 0;
            if (braces && _take('{')) {
                while (_more() && _peek() != '}') {
                    int d = _hex_digit(_peek());
                    if (d < 0 || v > 0x10FFFF) {
                        _fail(RegexFault::bad_escape_value, mark);
                        return false;
                    }
                    v = v * 16 + uint64_t(d);
                    ++_at;
                    ++digits;
                }
                if (!_take('}') || !digits) {
                    _fail(RegexFault::bad_escape_value, mark);
                    return false;
                }
            } else {
                for (size_t i = 0; i < n; ++i) {
                    int d = _more() ? _hex_digit(_peek()) : -1;
                    if (d < 0) {
                        _fail(RegexFault::bad_escape_value, mark);
                        return false;
                    }
                    v = v * 16 + uint64_t(d);
                    ++_at;
                }
            }
            if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
                // a surrogate is not a code point a text can hold: UTF-8
                // cannot write one, so a pattern cannot ask for one
                _fail(RegexFault::bad_escape_value, mark);
                return false;
            }
            out = char32_t(v);
            return true;
        }

        SGCL_INLINE_HOT static constexpr int _hex_digit(char c) noexcept {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        std::string_view _text;
        size_t _at = 0;
        RegexFault _fault = RegexFault::none;
        size_t _fault_at = 0;
        uint32_t _groups = 0;
        std::vector<Node> _nodes;
        std::vector<uint32_t> _kids;
        std::vector<uint32_t> _pieces;   // the open levels' branches and pieces, each level's run from its base up
        std::vector<CharClass> _classes;
        std::vector<GroupName> _names;
        // the text of each of _classes; the table of them past ClassScan
        // (a class's index + 1, 0 free, at most half full); the class
        // being read, its items' room kept from one class to the next; the
        // work of sealing them
        std::vector<ClassText> _class_texts;
        std::vector<uint32_t> _class_slots;
        CharClass _scratch;
        size_t _steps = 0;
    };
}
