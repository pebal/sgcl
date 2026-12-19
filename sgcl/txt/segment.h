//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/mixin/container_ops.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/tables.h>
#include <sgcl/txt/properties.h>
#include <sgcl/txt/detail/segment_tables.h>
#include <sgcl/txt/detail/dictionary.h>
#include <sgcl/txt/family.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <type_traits>

// The boundaries of a text: where one grapheme — what a human counts as a
// character — ends and the next begins (UAX #29). A range is a class
// constructed from the text, as sgcl::runes is: graphemes(s) looks like a
// call and is a construction, it allocates nothing per element, it decodes
// as it walks, and the slice it holds keeps the text's object alive, so a
// loop over a temporary is safe.
namespace sgcl::inline v1::txt {
    namespace detail {
        constexpr Gcb gcb_of(char32_t c) noexcept {
            if (c < 0x300) {
                // ASCII and Latin-1 without a table: only the controls,
                // CR and LF are anything but "other" down here
                if (c == U'\r') {
                    return Gcb::cr;
                }
                if (c == U'\n') {
                    return Gcb::lf;
                }
                if (c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xAD) {
                    return Gcb::control;
                }
                return Gcb::other;
            }
            return Gcb(value_of(c, segment_tables::GraphemeBreak));
        }

        SGCL_INLINE_HOT constexpr Incb incb_of(char32_t c) noexcept {
            return c < 0x300 ? Incb::other : Incb(value_of(c, segment_tables::IndicConjunctBreak));
        }

        // The rules of UAX #29 run left to right over one cluster, so the
        // whole left context a boundary needs is what this scan has seen
        // since the last boundary: whether an Extended_Pictographic is
        // waiting for its ZWJ (GB11), whether a consonant has passed a
        // linker (GB9c), and how many regional indicators are open
        // (GB12, GB13). A cluster is scanned from a boundary, so the state
        // starts empty and is carried forward.
        class ClusterState {
        public:
            constexpr void start(char32_t c) noexcept {
                auto k = gcb_of(c);
                auto i = incb_of(c);
                _pictographic = is_emoji_fn(c);
                _zwj_after_pictographic = false;
                _consonant = i == Incb::consonant;
                _linked = false;
                _regional = k == Gcb::regional_indicator ? 1 : 0;
            }

            // Whether a boundary falls between the code point last given
            // to start() or advance() and c
            constexpr bool breaks_before(char32_t prev, char32_t c) const noexcept {
                auto a = gcb_of(prev);
                auto b = gcb_of(c);
                if (a == Gcb::cr && b == Gcb::lf) {                                  // GB3
                    return false;
                }
                if (a == Gcb::control || a == Gcb::cr || a == Gcb::lf) {             // GB4
                    return true;
                }
                if (b == Gcb::control || b == Gcb::cr || b == Gcb::lf) {             // GB5
                    return true;
                }
                if (a == Gcb::l && (b == Gcb::l || b == Gcb::v || b == Gcb::lv || b == Gcb::lvt)) {   // GB6
                    return false;
                }
                if ((a == Gcb::lv || a == Gcb::v) && (b == Gcb::v || b == Gcb::t)) { // GB7
                    return false;
                }
                if ((a == Gcb::lvt || a == Gcb::t) && b == Gcb::t) {                 // GB8
                    return false;
                }
                if (b == Gcb::extend || b == Gcb::zwj) {                             // GB9
                    return false;
                }
                if (b == Gcb::spacing_mark) {                                        // GB9a
                    return false;
                }
                if (a == Gcb::prepend) {                                             // GB9b
                    return false;
                }
                if (_linked && incb_of(c) == Incb::consonant) {                      // GB9c
                    return false;
                }
                if (_zwj_after_pictographic && is_emoji_fn(c)) {                     // GB11
                    return false;
                }
                if (b == Gcb::regional_indicator && (_regional & 1)) {               // GB12, GB13
                    return false;
                }
                return true;                                                         // GB999
            }

            // c joins the cluster: carry what the rules ahead will need
            constexpr void advance(char32_t c) noexcept {
                auto k = gcb_of(c);
                auto i = incb_of(c);
                if (k == Gcb::zwj) {
                    // GB11 is ExtPict Extend* ZWJ × ExtPict: a joiner is
                    // not Extend, so a second one stands after no picture
                    // (ExtPict ZWJ ZWJ ExtPict breaks before the second
                    // picture, as ICU has it; the audit of 2026-10-09,
                    // txt-unicode 12)
                    _zwj_after_pictographic = _pictographic;
                    _pictographic = false;
                } else {
                    // GB11 wants Extend* between the picture and the joiner
                    _zwj_after_pictographic = false;
                    _pictographic = k == Gcb::extend ? _pictographic : is_emoji_fn(c);
                }
                if (i == Incb::linker) {
                    _linked = _consonant;
                } else if (i == Incb::consonant) {
                    _consonant = true;
                    _linked = false;
                } else if (i != Incb::extend) {
                    // GB9c wants only linkers and InCB extenders between
                    _consonant = false;
                    _linked = false;
                }
                _regional = k == Gcb::regional_indicator ? _regional + 1 : 0;
            }

        private:
            bool _pictographic = false;
            bool _zwj_after_pictographic = false;
            bool _consonant = false;
            bool _linked = false;
            unsigned _regional = 0;
        };

        // Word_Break, with the rules of UAX #29 over the code points that
        // rule WB4 does not absorb: X (Extend | Format | ZWJ)* counts as
        // X, so a letter with its accents is one letter to the rules that
        // look left and right. The scan therefore carries two streams —
        // the code point immediately before (rules WB3 to WB3d, which see
        // the absorbed ones) and the last two that survived WB4.
        SGCL_INLINE_HOT constexpr bool is_ahletter(Wb x) noexcept {
            return x == Wb::aletter || x == Wb::hebrew_letter;
        }

        SGCL_INLINE_HOT constexpr bool is_midnumletq(Wb x) noexcept {
            return x == Wb::mid_num_let || x == Wb::single_quote;
        }

        SGCL_INLINE_HOT constexpr Wb wb_of(char32_t c) noexcept {
            return Wb(value_of(c, segment_tables::WordBreak));
        }

        SGCL_INLINE_HOT constexpr bool wb_ignored(Wb x) noexcept {
            return x == Wb::extend || x == Wb::format || x == Wb::zwj;
        }

        // The class of the next code point that WB4 does not absorb,
        // after the one at pos, and nothing when the text ends first
        // A letter of the Latin alphabet, which every rule of this file
        // treats the same way and which most text is made of
        SGCL_INLINE_HOT constexpr bool ascii_letter(std::string_view text, size_t pos) noexcept {
            if (pos >= text.size()) {
                return false;
            }
            char c = text[pos];
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        }

        constexpr Wb wb_lookahead(std::string_view text, size_t pos) noexcept {
            while (pos < text.size()) {
                auto [c, n] = utf8::decode(text, pos);
                auto k = wb_of(c);
                if (!wb_ignored(k)) {
                    return k;
                }
                pos += n;
            }
            return Wb::other;
        }

        // Whether a word boundary falls before cur. prev is the code point
        // immediately before it, p and pp the last two that survived WB4,
        // ri the number of regional indicators open, and next the class
        // after cur for the rules that look one further (WB6, WB7b, WB12)
        constexpr bool word_breaks(char32_t prev, char32_t cur, Wb pp, Wb p, unsigned ri, Wb next) noexcept {
            auto a = wb_of(prev);
            auto b = wb_of(cur);
            if (a == Wb::cr && b == Wb::lf) {                                        // WB3
                return false;
            }
            if (a == Wb::newline || a == Wb::cr || a == Wb::lf) {                    // WB3a
                return true;
            }
            if (b == Wb::newline || b == Wb::cr || b == Wb::lf) {                    // WB3b
                return true;
            }
            if (a == Wb::zwj && is_emoji_fn(cur)) {                                  // WB3c
                return false;
            }
            if (a == Wb::wseg_space && b == Wb::wseg_space) {                        // WB3d
                return false;
            }
            if (wb_ignored(b)) {                                                     // WB4
                return false;
            }
            if (is_ahletter(p) && is_ahletter(b)) {                                  // WB5
                return false;
            }
            if (is_ahletter(p) && (b == Wb::mid_letter || is_midnumletq(b)) && is_ahletter(next)) {   // WB6
                return false;
            }
            if (is_ahletter(pp) && (p == Wb::mid_letter || is_midnumletq(p)) && is_ahletter(b)) {     // WB7
                return false;
            }
            if (p == Wb::hebrew_letter && b == Wb::single_quote) {                   // WB7a
                return false;
            }
            if (p == Wb::hebrew_letter && b == Wb::double_quote && next == Wb::hebrew_letter) {       // WB7b
                return false;
            }
            if (pp == Wb::hebrew_letter && p == Wb::double_quote && b == Wb::hebrew_letter) {         // WB7c
                return false;
            }
            if (p == Wb::numeric && b == Wb::numeric) {                              // WB8
                return false;
            }
            if (is_ahletter(p) && b == Wb::numeric) {                                // WB9
                return false;
            }
            if (p == Wb::numeric && is_ahletter(b)) {                                // WB10
                return false;
            }
            if (pp == Wb::numeric && (p == Wb::mid_num || is_midnumletq(p)) && b == Wb::numeric) {    // WB11
                return false;
            }
            if (p == Wb::numeric && (b == Wb::mid_num || is_midnumletq(b)) && next == Wb::numeric) {  // WB12
                return false;
            }
            if (p == Wb::katakana && b == Wb::katakana) {                            // WB13
                return false;
            }
            if ((is_ahletter(p) || p == Wb::numeric || p == Wb::katakana || p == Wb::extend_num_let)
                && b == Wb::extend_num_let) {                                        // WB13a
                return false;
            }
            if (p == Wb::extend_num_let && (is_ahletter(b) || b == Wb::numeric || b == Wb::katakana)) {   // WB13b
                return false;
            }
            if (b == Wb::regional_indicator && (ri & 1)) {                           // WB15, WB16
                return false;
            }
            return true;                                                             // WB999
        }

        // The end of the word that starts at pos. A word starts at a
        // boundary, and no rule reaches across one, so the scan starts
        // with no left context. A word of a script written without spaces
        // (Thai, Lao, Khmer, Burmese, Chinese and Japanese) is the
        // dictionary's where one is in the program (sgcl/txt/dictionaries/)
        constexpr size_t word_end(std::string_view text, size_t pos) noexcept {
            if (pos >= text.size()) {
                return text.size();
            }
            auto [first, n] = utf8::decode(text, pos);
            if (!std::is_constant_evaluated()) {
                if (auto* d = dictionary_of(first)) {
                    return dictionary_word_end(*d, text, pos);
                }
            }
            char32_t prev = first;
            Wb pp = Wb::other;
            Wb p = wb_of(first);
            unsigned ri = p == Wb::regional_indicator ? 1 : 0;
            pos += n;
            while (pos < text.size()) {
                // A run of Latin letters is one word by WB5, and nothing
                // before that rule can fire between two of them: the
                // rules that would are about marks, quotation and digits,
                // and an ASCII letter is none of those. So the run is
                // walked in one step rather than a step a letter, and the
                // lookahead WB6 needs is not made at all.
                if (ascii_letter(text, pos) && p == Wb::aletter) {
                    size_t start = pos;
                    while (ascii_letter(text, pos)) {
                        ++pos;
                    }
                    prev = char32_t(uint8_t(text[pos - 1]));
                    pp = Wb::aletter;
                    ri = 0;
                    if (pos > start) {
                        continue;
                    }
                }
                auto [c, w] = utf8::decode(text, pos);
                auto b = wb_of(c);
                // The class after cur is asked by WB6, WB7b and WB12 only,
                // where cur is a mid letter, a quote or a mid number, and
                // only there is it looked for: made for every code point,
                // each mark of "a" and 200 000 U+0301 walked the rest of
                // the run, 2·10¹⁰ steps (the audit of 2026-10-09,
                // txt-unicode 3). Where it is made, the run it walks
                // belongs to the next word or to this one's end, so each
                // run is walked once.
                bool asks_next = b == Wb::mid_letter || b == Wb::mid_num || is_midnumletq(b)
                              || b == Wb::double_quote;
                Wb next = asks_next ? wb_lookahead(text, pos + w) : Wb::other;
                if (word_breaks(prev, c, pp, p, ri, next)) {
                    break;
                }
                if (!wb_ignored(b)) {
                    pp = p;
                    p = b;
                    ri = b == Wb::regional_indicator ? ri + 1 : 0;
                }
                prev = c;
                pos += w;
            }
            return pos;
        }

        // The end of the cluster that starts at pos, or the size of the
        // text when pos is its last cluster
        constexpr size_t cluster_end(std::string_view text, size_t pos) noexcept {
            if (pos >= text.size()) {
                return text.size();
            }
            // Two ASCII characters always break apart — the classes they
            // can have are Other, Control, CR and LF, and of every pair
            // of those only CR before LF holds together (GB3). So a run
            // of Latin text is one character to a cluster and none of the
            // rules has to be asked. The character after has to be ASCII
            // too: an accent or a joiner behind a letter is not.
            if (uint8_t(text[pos]) < 0x80
                && (pos + 1 == text.size() || uint8_t(text[pos + 1]) < 0x80)) {
                return pos + (text[pos] == '\r' && pos + 1 < text.size() && text[pos + 1] == '\n' ? 2 : 1);
            }
            auto [prev, n] = utf8::decode(text, pos);
            pos += n;
            ClusterState state;
            state.start(prev);
            while (pos < text.size()) {
                auto [c, w] = utf8::decode(text, pos);
                if (state.breaks_before(prev, c)) {
                    break;
                }
                state.advance(c);
                prev = c;
                pos += w;
            }
            return pos;
        }
    }

    namespace detail {
        // Sentence_Break, the rules of UAX #29 again, with two things
        // the others do not have: the default is *not* to break (SB998),
        // and the tail of a sentence is a little grammar of its own —
        // (STerm | ATerm) Close* Sp* (Sep | CR | LF)? — which the scan
        // keeps as state, because every rule from SB8 on asks where in it
        // the text stands. Rule SB5 absorbs Extend and Format as WB4 does.
        SGCL_INLINE_HOT constexpr Sb sb_of(char32_t c) noexcept {
            return Sb(value_of(c, segment_tables::SentenceBreak));
        }

        SGCL_INLINE_HOT constexpr bool sb_ignored(Sb x) noexcept {
            return x == Sb::extend || x == Sb::format;
        }

        SGCL_INLINE_HOT constexpr bool sb_paragraph(Sb x) noexcept {
            return x == Sb::sep || x == Sb::cr || x == Sb::lf;
        }

        // Rule SB8 looks forward over what cannot end a sentence for a
        // lower case letter: ATerm Close* Sp* × (¬(OLetter | Upper | Lower
        // | Sep | CR | LF | STerm | ATerm))* Lower
        //
        // The answer is kept with the place the look stopped: from any
        // position up to there it passes the same code points and gives
        // the same answer, and the scan of a sentence only moves forward.
        // Asked afresh at every position of an open tail, "x." and a
        // million spaces were 5·10¹¹ steps (the audit of 2026-10-09,
        // txt-unicode 3).
        struct SbLowerAhead {
            size_t stop = 0;       // where the last look stopped
            bool lower = false;    // what it found
            bool known = false;

            constexpr bool from(std::string_view text, size_t pos) noexcept {
                if (known && pos <= stop) {
                    return lower;
                }
                known = true;
                while (pos < text.size()) {
                    auto [c, n] = utf8::decode(text, pos);
                    auto k = sb_of(c);
                    if (k == Sb::lower) {
                        stop = pos;
                        return lower = true;
                    }
                    if (k == Sb::oletter || k == Sb::upper || k == Sb::sterm || k == Sb::aterm || sb_paragraph(k)) {
                        stop = pos;
                        return lower = false;
                    }
                    pos += n;
                }
                stop = pos;
                return lower = false;
            }
        };

        // The tail the rules from SB8 on ask about
        struct SentenceTail {
            Sb term = Sb::other;   // the aterm or sterm that opened it
            bool closed = false;   // a Close has passed
            bool spaced = false;   // a Sp has passed

            SGCL_INLINE_HOT constexpr bool open() const noexcept {
                return term == Sb::aterm || term == Sb::sterm;
            }

            constexpr void advance(Sb k) noexcept {
                if (k == Sb::aterm || k == Sb::sterm) {
                    term = k;
                    closed = spaced = false;
                } else if (open()) {
                    if (k == Sb::close && !spaced) {
                        closed = true;
                    } else if (k == Sb::sp) {
                        spaced = true;
                    } else {
                        term = Sb::other;   // the tail is broken, or a paragraph ends it
                        closed = spaced = false;
                    }
                }
            }
        };

        constexpr bool sentence_breaks(std::string_view text, size_t at, char32_t prev, char32_t cur,
                                       Sb pp, Sb p, const SentenceTail& tail, SbLowerAhead& ahead) noexcept {
            auto a = sb_of(prev);
            auto b = sb_of(cur);
            if (a == Sb::cr && b == Sb::lf) {                                   // SB3
                return false;
            }
            if (sb_paragraph(a)) {                                              // SB4
                return true;
            }
            if (sb_ignored(b)) {                                                // SB5
                return false;
            }
            if (p == Sb::aterm && b == Sb::numeric) {                           // SB6
                return false;
            }
            if ((pp == Sb::upper || pp == Sb::lower) && p == Sb::aterm && b == Sb::upper) {   // SB7
                return false;
            }
            // SB8 reads from cur itself: a lower case letter reached over
            // what cannot end a sentence keeps the sentence open, and an
            // upper case letter or another terminator stops the search
            if (tail.term == Sb::aterm && ahead.from(text, at)) {               // SB8
                return false;
            }
            if (tail.open() && (b == Sb::scontinue || b == Sb::sterm || b == Sb::aterm)) {    // SB8a
                return false;
            }
            if (tail.open() && !tail.spaced && (b == Sb::close || b == Sb::sp || sb_paragraph(b))) {   // SB9
                return false;
            }
            if (tail.open() && (b == Sb::sp || sb_paragraph(b))) {              // SB10
                return false;
            }
            if (tail.open()) {                                                  // SB11
                return true;
            }
            return false;                                                       // SB998
        }

        // Line_Break, UAX #14. Two things set it apart from the rules
        // above. Its default is to break (LB31), and its rules reach
        // across a break opportunity — rule LB15a asks what stood before
        // an opening quotation mark, which may be on the other side of a
        // break — so the scan cannot start afresh at every segment the
        // way the others do, and the state below travels with the
        // iterator. Rule LB1 is already in the table: AI, SG, XX and the
        // unassigned are AL there, CJ is NS, and SA is CM or AL by its
        // category.
        //
        // The scripts that write without spaces — Thai, Lao, Khmer,
        // Burmese — are where this table cannot answer alone: where a line
        // may be broken in them follows from the words, and the words are
        // found only with a dictionary of the language. Resolving SA to AL
        // is the standard's own fallback for an implementation without
        // one, and with it a run of those letters never breaks at all
        // (LB28 holds AL to AL): a Thai sentence is one unbreakable piece.
        // With a dictionary in the program (sgcl/txt/dictionaries/) the
        // line_breaks iterator breaks such a run between its words, which
        // is rule LB1's intent; without one the fallback stands.
        SGCL_INLINE_HOT constexpr Lb lb_of(char32_t c) noexcept {
            return Lb(value_of(c, segment_tables::LineBreak));
        }

        SGCL_INLINE_HOT constexpr bool lb_east_asian(char32_t c) noexcept {
            return in_set(c, segment_tables::EastAsian);
        }

        SGCL_INLINE_HOT constexpr bool lb_combining(Lb x) noexcept {
            return x == Lb::cm || x == Lb::zwj;
        }

        // Rule LB9 attaches CM and ZWJ to what they follow, unless that
        // is a break of its own (LB10 then makes them AL)
        SGCL_INLINE_HOT constexpr bool lb_attaches(Lb x) noexcept {
            return x != Lb::bk && x != Lb::cr && x != Lb::lf && x != Lb::nl && x != Lb::sp && x != Lb::zw;
        }

        struct LbPoint {
            Lb kind = Lb::al;    // with LB10 applied by the caller
            Lb last = Lb::al;    // the last code point passed, for LB8a
            char32_t c = 0;
            size_t next = 0;
            bool eot = true;
        };

        // The code point at pos with rules LB9 and LB10 applied: the
        // combining marks that attach to it are passed over, so that a
        // lookahead sees what the rules speak about
        constexpr LbPoint lb_read(std::string_view text, size_t pos) noexcept {
            if (pos >= text.size()) {
                return {};
            }
            auto [c, n] = utf8::decode(text, pos);
            LbPoint out{lb_of(c), lb_of(c), c, pos + n, false};
            if (lb_attaches(out.kind)) {
                while (out.next < text.size()) {
                    auto [x, w] = utf8::decode(text, out.next);
                    auto k = lb_of(x);
                    if (!lb_combining(k)) {
                        break;
                    }
                    out.last = k;
                    out.next += w;
                }
            }
            // LB10: a combining mark the scan lands on is one no code
            // point could attach it to, and it counts as a letter
            if (lb_combining(out.kind)) {
                out.kind = Lb::al;
            }
            return out;
        }

        // What the rules from LB8 on need to know about the text to the
        // left of the position being decided
        struct LineState {
            Lb pp = Lb::al;            // the class two code points back
            Lb p = Lb::al;             // the class one code point back
            char32_t pp_char = 0;
            char32_t p_char = 0;
            Lb pre_sp = Lb::al;        // the class before the run of spaces
            char32_t pre_sp_char = 0;
            Lb p_raw = Lb::al;         // the last code point read, marks and all (LB8a)
            bool sot = true;           // nothing read yet
            bool sot_before_p = true;  // p was the first code point
            bool zw = false;           // a ZW is open, spaces may follow (LB8)
            bool qu_pi = false;        // an initial quotation mark is open (LB15a)
            bool nu = false;           // NU (SY | IS)* so far (LB25)
            bool nu_close = false;     // ... and then one CL or CP
            unsigned ri = 0;           // the regional indicators open (LB30a)
        };

        SGCL_INLINE_HOT constexpr bool lb_pi(char32_t c) noexcept {
            return category_of_fn(c) == category::initial_punctuation;
        }

        SGCL_INLINE_HOT constexpr bool lb_pf(char32_t c) noexcept {
            return category_of_fn(c) == category::final_punctuation;
        }

        SGCL_INLINE_HOT constexpr bool lb_dotted_circle(char32_t c) noexcept {
            return c == 0x25CC;
        }

        SGCL_INLINE_HOT constexpr bool lb_brahmic(Lb x, char32_t c) noexcept {
            return x == Lb::ak || x == Lb::as || lb_dotted_circle(c);
        }

        SGCL_INLINE_HOT constexpr bool lb_al_hl(Lb x) noexcept {
            return x == Lb::al || x == Lb::hl;
        }

        SGCL_INLINE_HOT constexpr bool lb_hangul(Lb x) noexcept {
            return x == Lb::jl || x == Lb::jv || x == Lb::jt || x == Lb::h2 || x == Lb::h3;
        }

        // Whether a line may be broken before the code point at `at`
        constexpr bool line_breaks_before(const LineState& s, std::string_view text, size_t at) noexcept {
            auto cur = lb_read(text, at);
            auto b = cur.kind;
            auto next = lb_read(text, cur.next);
            if (s.sot) {                                                        // LB2
                return false;
            }
            if (s.p == Lb::bk) {                                                // LB4
                return true;
            }
            if (s.p == Lb::cr && b == Lb::lf) {                                 // LB5
                return false;
            }
            if (s.p == Lb::cr || s.p == Lb::lf || s.p == Lb::nl) {              // LB5
                return true;
            }
            if (b == Lb::bk || b == Lb::cr || b == Lb::lf || b == Lb::nl) {     // LB6
                return false;
            }
            if (b == Lb::sp || b == Lb::zw) {                                   // LB7
                return false;
            }
            if (s.zw) {                                                         // LB8
                return true;
            }
            if (s.p_raw == Lb::zwj) {                                           // LB8a
                return false;
            }
            if (b == Lb::wj || s.p == Lb::wj) {                                 // LB11
                return false;
            }
            if (s.p == Lb::gl) {                                                // LB12
                return false;
            }
            if (b == Lb::gl && s.p != Lb::sp && s.p != Lb::ba && s.p != Lb::hy) {   // LB12a
                return false;
            }
            if (b == Lb::cl || b == Lb::cp || b == Lb::ex || b == Lb::sy) {     // LB13
                return false;
            }
            if (s.pre_sp == Lb::op) {                                           // LB14
                return false;
            }
            if (s.qu_pi) {                                                      // LB15a
                return false;
            }
            if (b == Lb::qu && lb_pf(cur.c)) {                                  // LB15b
                auto k = next.kind;
                if (next.eot || k == Lb::sp || k == Lb::gl || k == Lb::wj || k == Lb::cl || k == Lb::qu
                    || k == Lb::cp || k == Lb::ex || k == Lb::is || k == Lb::sy || k == Lb::bk
                    || k == Lb::cr || k == Lb::lf || k == Lb::nl || k == Lb::zw) {
                    return false;
                }
            }
            if (s.p == Lb::sp && b == Lb::is && next.kind == Lb::nu) {          // LB15c
                return true;
            }
            if (b == Lb::is) {                                                  // LB15d
                return false;
            }
            if ((s.pre_sp == Lb::cl || s.pre_sp == Lb::cp) && b == Lb::ns) {    // LB16
                return false;
            }
            if (s.pre_sp == Lb::b2 && b == Lb::b2) {                            // LB17
                return false;
            }
            if (s.p == Lb::sp) {                                                // LB18
                return true;
            }
            if (b == Lb::qu && !lb_pi(cur.c)) {                                 // LB19
                return false;
            }
            if (s.p == Lb::qu && !lb_pf(s.p_char)) {                            // LB19
                return false;
            }
            if (b == Lb::qu && !lb_east_asian(s.p_char)) {                      // LB19a
                return false;
            }
            if (b == Lb::qu && (next.eot || !lb_east_asian(next.c))) {          // LB19a
                return false;
            }
            if (s.p == Lb::qu && !lb_east_asian(cur.c)) {                       // LB19a
                return false;
            }
            if (s.p == Lb::qu && (s.sot_before_p || !lb_east_asian(s.pp_char))) {   // LB19a
                return false;
            }
            if (b == Lb::cb || s.p == Lb::cb) {                                 // LB20
                return true;
            }
            if ((s.p == Lb::hy || s.p_char == 0x2010) && b == Lb::al            // LB20a
                && (s.sot_before_p || s.pp == Lb::bk || s.pp == Lb::cr || s.pp == Lb::lf || s.pp == Lb::nl
                    || s.pp == Lb::sp || s.pp == Lb::zw || s.pp == Lb::cb || s.pp == Lb::gl)) {
                return false;
            }
            if (b == Lb::ba || b == Lb::hy || b == Lb::ns || s.p == Lb::bb) {   // LB21
                return false;
            }
            if (s.pp == Lb::hl && b != Lb::hl                                   // LB21a
                && (s.p == Lb::hy || (s.p == Lb::ba && !lb_east_asian(s.p_char)))) {
                return false;
            }
            if (s.p == Lb::sy && b == Lb::hl) {                                 // LB21b
                return false;
            }
            if (b == Lb::in) {                                                  // LB22
                return false;
            }
            if ((lb_al_hl(s.p) && b == Lb::nu) || (s.p == Lb::nu && lb_al_hl(b))) {   // LB23
                return false;
            }
            if ((s.p == Lb::pr && (b == Lb::id || b == Lb::eb || b == Lb::em))   // LB23a
                || ((s.p == Lb::id || s.p == Lb::eb || s.p == Lb::em) && b == Lb::po)) {
                return false;
            }
            if (((s.p == Lb::pr || s.p == Lb::po) && lb_al_hl(b))                // LB24
                || (lb_al_hl(s.p) && (b == Lb::pr || b == Lb::po))) {
                return false;
            }
            if (s.nu && (b == Lb::po || b == Lb::pr)) {                          // LB25
                return false;
            }
            if (s.nu && !s.nu_close && b == Lb::nu) {                            // LB25
                return false;
            }
            if ((s.p == Lb::po || s.p == Lb::pr) && b == Lb::nu) {               // LB25
                return false;
            }
            if ((s.p == Lb::po || s.p == Lb::pr) && b == Lb::op) {               // LB25
                auto after = next.kind == Lb::is ? lb_read(text, next.next) : next;
                if (after.kind == Lb::nu && !after.eot) {
                    return false;
                }
            }
            if ((s.p == Lb::hy || s.p == Lb::is) && b == Lb::nu) {               // LB25
                return false;
            }
            if ((s.p == Lb::jl && (b == Lb::jl || b == Lb::jv || b == Lb::h2 || b == Lb::h3))   // LB26
                || ((s.p == Lb::jv || s.p == Lb::h2) && (b == Lb::jv || b == Lb::jt))
                || ((s.p == Lb::jt || s.p == Lb::h3) && b == Lb::jt)) {
                return false;
            }
            if ((lb_hangul(s.p) && b == Lb::po) || (s.p == Lb::pr && lb_hangul(b))) {   // LB27
                return false;
            }
            if (lb_al_hl(s.p) && lb_al_hl(b)) {                                  // LB28
                return false;
            }
            if (s.p == Lb::ap && (lb_brahmic(b, cur.c) && b != Lb::vf && b != Lb::vi)) {   // LB28a
                return false;
            }
            if (lb_brahmic(s.p, s.p_char) && (b == Lb::vf || b == Lb::vi)) {     // LB28a
                return false;
            }
            if (lb_brahmic(s.pp, s.pp_char) && s.p == Lb::vi                     // LB28a
                && (b == Lb::ak || lb_dotted_circle(cur.c))) {
                return false;
            }
            if (lb_brahmic(s.p, s.p_char) && lb_brahmic(b, cur.c) && next.kind == Lb::vf && !next.eot) {   // LB28a
                return false;
            }
            if (s.p == Lb::is && lb_al_hl(b)) {                                  // LB29
                return false;
            }
            if (((lb_al_hl(s.p) || s.p == Lb::nu) && b == Lb::op && !lb_east_asian(cur.c))   // LB30
                || (s.p == Lb::cp && !lb_east_asian(s.p_char) && (lb_al_hl(b) || b == Lb::nu))) {
                return false;
            }
            if (b == Lb::ri && (s.ri & 1)) {                                     // LB30a
                return false;
            }
            if (s.p == Lb::eb && b == Lb::em) {                                  // LB30b
                return false;
            }
            if (b == Lb::em && is_emoji_fn(s.p_char) && category_of_fn(s.p_char) == category::unassigned) {   // LB30b
                return false;
            }
            return true;                                                         // LB31
        }

        // The code point at `at` is taken into the line: carry the state
        // Whether the rules can be passed over for the letter at `at`.
        // LB28 holds two letters of an alphabet together, and between two
        // Latin ones no earlier rule can fire — but only while nothing is
        // open that reaches across them: a zero width space, an initial
        // quotation mark, a run of digits, a regional indicator.
        SGCL_INLINE_HOT constexpr bool lb_plain_letter(const LineState& s, std::string_view text, size_t at) noexcept {
            return ascii_letter(text, at) && s.p == Lb::al && !s.sot
                && !s.zw && !s.qu_pi && !s.nu && !s.nu_close && s.ri == 0;
        }

        constexpr void line_advance(LineState& s, std::string_view text, size_t at) noexcept {
            auto cur = lb_read(text, at);
            auto b = cur.kind;
            if (b == Lb::sp) {
                // The run of spaces leaves pre_sp where it was
            } else if (b == Lb::zw) {
                s.zw = true;
                s.pre_sp = b;
                s.pre_sp_char = cur.c;
            } else {
                s.zw = false;
                s.pre_sp = b;
                s.pre_sp_char = cur.c;
            }
            if (b != Lb::sp) {
                // LB15a: an initial quotation mark with the right context
                // stays open across the spaces that follow it
                s.qu_pi = b == Lb::qu && lb_pi(cur.c)
                    && (s.sot || s.p == Lb::bk || s.p == Lb::cr || s.p == Lb::lf || s.p == Lb::nl
                        || s.p == Lb::op || s.p == Lb::qu || s.p == Lb::gl || s.p == Lb::sp || s.p == Lb::zw);
                if (b == Lb::nu) {
                    s.nu = true;
                    s.nu_close = false;
                } else if (s.nu && !s.nu_close && (b == Lb::sy || b == Lb::is)) {
                    // the run goes on
                } else if (s.nu && !s.nu_close && (b == Lb::cl || b == Lb::cp)) {
                    s.nu_close = true;
                } else {
                    s.nu = false;
                    s.nu_close = false;
                }
                s.ri = b == Lb::ri ? s.ri + 1 : 0;
            }
            s.pp = s.p;
            s.pp_char = s.p_char;
            s.p = b;
            s.p_char = cur.c;
            s.p_raw = cur.last;
            s.sot_before_p = s.sot;
            s.sot = false;
        }

        // The end of the sentence that starts at pos
        constexpr size_t sentence_end(std::string_view text, size_t pos) noexcept {
            if (pos >= text.size()) {
                return text.size();
            }
            auto [first, n] = utf8::decode(text, pos);
            char32_t prev = first;
            Sb pp = Sb::other;
            Sb p = sb_of(first);
            SentenceTail tail;
            SbLowerAhead ahead;
            tail.advance(p);
            pos += n;
            while (pos < text.size()) {
                auto [c, w] = utf8::decode(text, pos);
                auto b = sb_of(c);
                if (sentence_breaks(text, pos, prev, c, pp, p, tail, ahead)) {
                    break;
                }
                if (!sb_ignored(b)) {
                    pp = p;
                    p = b;
                    tail.advance(b);
                }
                prev = c;
                pos += w;
            }
            return pos;
        }
    }

    namespace detail {
        // The ranges of this header differ in one thing only — the
        // function that finds the end of a segment — so they are one
        // class over it, as runes is over the code points: constructed
        // from the text, holding the slice so that a loop over a
        // temporary is safe, allocating nothing per element, deciding as
        // it walks. The element is a slice of the text. Keep, when given,
        // passes over the segments it refuses (words: the runs between
        // the words).
        template<auto End, auto Keep = nullptr>
        class SegmentRange
        : public sgcl::mixin::container_ops<SegmentRange<End, Keep>, string_slice> {
        public:
            using value_type = string_slice;
            using families = sgcl::families<family::segments>;
            using size_type = size_t;

            class iterator {
            public:
                using iterator_category = std::forward_iterator_tag;
                using value_type = string_slice;
                using difference_type = ptrdiff_t;
                using reference = string_slice;
                using pointer = void;

                iterator() noexcept = default;

                SGCL_INLINE_HOT string_slice operator*() const noexcept {
                    // rules-lint: ok E5: _pos <= _end lie in the text, from the iterator's own walk
                    return _text.subslice(_pos, _end - _pos);
                }

                SGCL_INLINE_HOT iterator& operator++() noexcept {
                    _pos = _end;
                    _end = End(_text.as_string_view(), _pos);
                    _skip();
                    return *this;
                }

                SGCL_INLINE_HOT iterator operator++(int) noexcept {
                    iterator t = *this;
                    ++*this;
                    return t;
                }

                SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                    return a._pos == b._pos;
                }

                // The byte position of the segment in the text, and its size
                SGCL_INLINE_HOT size_t pos() const noexcept {
                    return _pos;
                }

                SGCL_INLINE_HOT size_t size() const noexcept {
                    return _end - _pos;
                }

            private:
                friend class SegmentRange;

                SGCL_INLINE_HOT iterator(const string_slice& text, size_t pos) noexcept
                : _text(text)
                , _pos(pos)
                , _end(End(text.as_string_view(), pos)) {
                    _skip();
                }

                // On past the segments Keep refuses
                void _skip() noexcept {
                    if constexpr (Keep != nullptr) {
                        auto view = _text.as_string_view();
                        while (_pos < view.size() && !Keep(view.substr(_pos, _end - _pos))) {
                            _pos = _end;
                            _end = End(view, _pos);
                        }
                    }
                }

                string_slice _text;
                size_t _pos = 0;
                size_t _end = 0;
            };

            using const_iterator = iterator;

            SegmentRange() noexcept = default;

            // A copy is the range again; a range moved from is the empty
            // one, as the one made with nothing
            SegmentRange(const SegmentRange&) = default;
            SegmentRange& operator=(const SegmentRange&) = default;

            SGCL_INLINE_HOT SegmentRange(SegmentRange&& other) noexcept
            : _text(other._text) {
                other._text = string_slice();
            }

            SGCL_INLINE_HOT SegmentRange& operator=(SegmentRange&& other) noexcept {
                if (this != &other) {
                    _text = other._text;
                    other._text = string_slice();
                }
                return *this;
            }

            // The segments hold the text: the slice given and its owner (a
            // string, a piece of one), no copy; text without an owner is
            // copied into a string by the caller (DESIGN 825)
            SGCL_INLINE_HOT explicit SegmentRange(const string_slice& text) noexcept
            : _text(text) {
            }

            // A whole string, held through a slice of all of it: the same
            // object, no copy (DESIGN 978); a literal, a std::string or a
            // string_view comes as a string made once, which the range holds
            SGCL_INLINE_HOT explicit SegmentRange(const string& text) noexcept
            : _text(text.as_slice()) {
            }

            SGCL_INLINE_HOT iterator begin() const noexcept {
                return iterator(_text, 0);
            }

            SGCL_INLINE_HOT iterator end() const noexcept {
                return iterator(_text, _text.size());
            }

            // No segment: an empty text, or, where Keep refuses some, none
            // it keeps (" . " has no words)
            SGCL_INLINE_HOT bool empty() const noexcept {
                if constexpr (Keep != nullptr) {
                    return begin() == end();
                } else {
                    return _text.empty();
                }
            }

            // Walked and counted, not stored
            size_type count() const noexcept {
                size_t n = 0;
                auto view = _text.as_string_view();
                for (size_t pos = 0; pos < view.size();) {
                    size_t end = End(view, pos);
                    if constexpr (Keep != nullptr) {
                        n += Keep(view.substr(pos, end - pos));
                    } else {
                        ++n;
                    }
                    pos = end;
                }
                return n;
            }

            SGCL_INLINE_HOT const string_slice& text() const noexcept {
                return _text;
            }

        private:
            string_slice _text;
        };
    }

    // graphemes: the grapheme clusters of a text, each a slice of it —
    // what a human counts as a character, which a code point is not: "é"
    // written as e plus a combining acute is one, a flag is two regional
    // indicators, an emoji with a skin tone is three code points, and a
    // Devanagari \u0915\u093F is a consonant with its vowel sign.
    using graphemes = detail::SegmentRange<detail::cluster_end>;

    namespace detail {
        // A segment of the word boundaries that is a word: one with a
        // letter or a digit in it
        SGCL_API bool is_word_segment(std::string_view s) noexcept;
    }

    // word_breaks: the text cut at every word boundary — the words
    // themselves and the runs between them, which is what UAX #29 defines
    // and what a double click and a text put back together need. A run of
    // spaces is one segment (rule WB3d) while each punctuation mark is its
    // own; "don't" and "3.14" are one each, because the rules keep an
    // apostrophe and a decimal point inside a word.
    using word_breaks = detail::SegmentRange<detail::word_end>;

    // words: the words alone, the segments of word_breaks with a letter
    // or a digit in them — "can't stop, won't stop" is four
    using words = detail::SegmentRange<detail::word_end, &detail::is_word_segment>;

    // sentences: the text cut where one sentence ends and the next
    // begins. A full stop is not enough and not always needed: "i.e." and
    // "U.S.A." stay inside one, a stop followed by a lower case letter
    // ends nothing, and a line separator ends a sentence without any
    // punctuation at all. Every byte of the text belongs to exactly one
    // sentence, the space after the stop with the sentence it closes.
    //
    // These are the rules of the annex and nothing more, so an initial
    // before a capitalised name — "Pan J. Kowalski" — is two sentences:
    // to do better one needs a list of the abbreviations of a language,
    // which is a tailoring the annex leaves to the caller.
    using sentences = detail::SegmentRange<detail::sentence_end>;

    // line_breaks: the text cut at every place a line may be broken
    // (UAX #14) — after a space, after a hyphen, between two ideographs,
    // and never between a number and its decimal mark or inside "(a)".
    // Every element is a piece that must stay together, its trailing
    // spaces included, so a renderer lays them one after another and
    // starts a new line where the next will not fit; wrap() does exactly
    // that over columns().
    //
    // Its iterator carries state, where the other ranges of this header
    // start afresh at every segment: rule LB15a asks what stood before an
    // opening quotation mark, and that may be on the other side of a
    // break opportunity, so the scan has to run from the beginning of the
    // text. Walking the range is still linear.
    class line_breaks
    : public sgcl::mixin::container_ops<line_breaks, string_slice> {
    public:
        using value_type = string_slice;
        using families = sgcl::families<family::segments>;
        using size_type = size_t;

        class iterator {
        public:
            using iterator_category = std::forward_iterator_tag;
            using value_type = string_slice;
            using difference_type = ptrdiff_t;
            using reference = string_slice;
            using pointer = void;

            iterator() noexcept = default;

            SGCL_INLINE_HOT string_slice operator*() const noexcept {
                // rules-lint: ok E5: _pos <= _end lie in the text, from the iterator's own walk
                return _text.subslice(_pos, _end - _pos);
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                _pos = _end;
                _scan();
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                iterator t = *this;
                ++*this;
                return t;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._pos == b._pos;
            }

            SGCL_INLINE_HOT size_t pos() const noexcept {
                return _pos;
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return _end - _pos;
            }

        private:
            friend class line_breaks;

            SGCL_INLINE_HOT iterator(const string_slice& text, size_t pos) noexcept
            : _text(text)
            , _pos(pos)
            , _end(pos) {
                if (pos == 0) {
                    _scan();
                }
            }

            SGCL_API void _scan() noexcept;

            // A run of a script with a dictionary begins (or a word of it
            // after a break): where its first word ends (LB1)
            SGCL_API void _dictionary_enter(std::string_view v, size_t at) noexcept;

            string_slice _text;
            const detail::Dictionary* _dict = nullptr;
            size_t _dict_next = 0;
            detail::LineState _state;
            size_t _pos = 0;
            size_t _end = 0;
        };

        using const_iterator = iterator;

        line_breaks() noexcept = default;

        // A copy is the range again; a range moved from is the empty
        // one, as the one made with nothing
        line_breaks(const line_breaks&) = default;
        line_breaks& operator=(const line_breaks&) = default;

        SGCL_INLINE_HOT line_breaks(line_breaks&& other) noexcept
        : _text(other._text) {
            other._text = string_slice();
        }

        SGCL_INLINE_HOT line_breaks& operator=(line_breaks&& other) noexcept {
            if (this != &other) {
                _text = other._text;
                other._text = string_slice();
            }
            return *this;
        }

        // The text held as the ranges above hold theirs
        // A whole string, held through a slice of all of it (DESIGN 978)
        SGCL_INLINE_HOT explicit line_breaks(const string& text) noexcept
        : line_breaks(text.as_slice()) {
        }

        SGCL_INLINE_HOT explicit line_breaks(const string_slice& text) noexcept
        : _text(text) {
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(_text, 0);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(_text, _text.size());
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _text.empty();
        }

        SGCL_API size_type count() const noexcept;

        SGCL_INLINE_HOT const string_slice& text() const noexcept {
            return _text;
        }

    private:
        string_slice _text;
    };

    // wrap: the text as lines no wider than the given number of columns,
    // cut only where UAX #14 allows and at the hard breaks the text
    // already has. A line is a slice of the text with its trailing spaces
    // dropped, so nothing is copied; a piece that is wider than the limit
    // on its own gets a line of its own and overflows it, because the
    // alternative is cutting a word in half. The width is counted in
    // terminal cells (columns), which is what a monospaced renderer and a
    // table of columns need. The lines hold the text as the ranges above
    // hold theirs: the slice given and its owner, no copy
    SGCL_API vector<string_slice> wrap(const string& text, size_t width) noexcept;

    SGCL_API vector<string_slice> wrap(const string_slice& text, size_t width) noexcept;

    // Whether the words of a script are found with a dictionary in this
    // program: Thai, Lao, Khmer and Myanmar (Burmese), and Han, Hiragana and
    // Katakana (one dictionary of Chinese and Japanese words). Their headers
    // are sgcl/txt/dictionaries/; without one, word_breaks cuts such a run
    // between every letter and line_breaks never cuts it.
    SGCL_API bool has_dictionary(script s) noexcept;

    // truncate: the text cut to fit the given number of columns, with the
    // ellipsis counted inside that number and the cut made at a grapheme
    // boundary — never in the middle of a character, however many code
    // points it is. A text that already fits comes back as it was, the
    // same object; a limit too small for the ellipsis alone gives the
    // widest prefix of the ellipsis that fits.
    SGCL_API string truncate(const string& text, size_t width, const string& ellipsis);

    SGCL_INLINE_HOT string truncate(const string& text, size_t width) {
        return truncate(text, width, "…");
    }

    // The number of graphemes: what to count when a limit is a number of
    // characters a reader would count, where size() is bytes and
    // rune_count() code points. The text is only read, a string_view,
    // counted where it lies: nothing is copied
    SGCL_INLINE_HOT size_t grapheme_count(string_view text) noexcept {
        size_t n = 0;
        for (size_t pos = 0; pos < text.size(); pos = detail::cluster_end(text, pos)) {
            ++n;
        }
        return n;
    }

    // Moving a cursor over the text: the start of the grapheme that holds
    // pos (pos itself when it is a boundary), the boundary after pos and
    // the last one before it. What a caret, a left arrow and a backspace
    // move by — never half a character, however many code points it is. A
    // position past the end is the end, and prev of 0 is 0; from a
    // position inside a grapheme, next goes to its end and prev to its
    // start, so a cursor that starts astray is put right by either. The
    // text is only read, a string_view, where it lies.
    SGCL_API size_t grapheme_start(string_view text, size_t pos) noexcept;

    SGCL_INLINE_HOT size_t grapheme_next(string_view text, size_t pos) noexcept {
        return detail::cluster_end(text, grapheme_start(text, pos));
    }

    // Scanned from the start of the text, the rules of UAX #29 running one
    // way only: a text is usually a line, and a cursor is not a loop
    SGCL_API size_t grapheme_prev(string_view text, size_t pos) noexcept;
}
