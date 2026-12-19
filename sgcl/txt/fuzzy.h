//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/properties.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Fuzzy matching as a command palette and a picker of files do it (fzf,
// VS Code's quick open, Sublime's goto anything): the pattern's characters
// in the text in order, not necessarily together, and of the ways they can
// be placed the one a person means — at the starts of words, together, near
// one another. Written here: an alignment of the pattern against the text
// by dynamic programming in the manner of Smith and Waterman's local
// alignment (J. Mol. Biol. 147, 1981), with gaps that cost to open and less
// to extend, over code points.
//
// The score of a placement:
//   - every character of the pattern matched: Match;
//   - where it lands: the start of the text Start, after a separator (a
//     space, / \ _ - . : , ; and the like) Word, a capital after a small
//     letter or a digit after a letter Camel; the first character of the
//     pattern counts its place twice;
//   - right after the character before it: Together more;
//   - between two matched characters: GapOpen for the first character
//     skipped and GapExtend for each one more; before the first and after
//     the last nothing, so a long path is not worth less than a short one
//     for its length alone.
// The best placement is found exactly, in time the pattern's length times
// the text's; its positions too while that product is under a million,
// past which the positions are those of the leftmost placement (the score
// stays the best one's).
namespace sgcl::inline v1::txt {
    // How characters are compared
    struct fuzzy_options {
        // a pattern with a capital letter in it is matched with case,
        // one with none without (fzf's and Vim's smart case); false: never
        // with case
        bool smart_case = true;
        // a letter with accents matches the letter without them, and a
        // pattern of either matches both ("lodz" finds "Łódź")
        bool ignore_accents = true;
    };

    // A pattern found in a text: how well, and where — the byte of the text
    // at which each character of the pattern was matched, for highlighting
    struct fuzzy_match {
        int score = 0;
        vector<size_t> positions;
    };

    namespace detail {
        // The weights (above)
        inline constexpr int FuzzyMatch = 16;
        inline constexpr int FuzzyStart = 10;
        inline constexpr int FuzzyWord = 9;
        inline constexpr int FuzzyCamel = 7;
        inline constexpr int FuzzyTogether = 5;
        inline constexpr int FuzzyGapOpen = 3;
        inline constexpr int FuzzyGapExtend = 1;
        inline constexpr int FuzzyNone = std::numeric_limits<int>::min() / 2;
        inline constexpr size_t FuzzyTraceLimit = size_t(1) << 20;

        // A character as it is compared: lowered unless with case, its
        // accents dropped (the base of its canonical decomposition, and the
        // few Latin letters with a stroke, which have none)
        SGCL_API char32_t fuzzy_key(char32_t c, bool with_case, bool accents) noexcept;

        // What kind of place a character stands in, for the bonus
        enum class FuzzyClass : uint8_t { separator, lower, upper, digit, other };

        SGCL_INLINE_HOT FuzzyClass fuzzy_class(char32_t c) noexcept {
            if (c < 0x80) {
                if (c >= 'a' && c <= 'z') {
                    return FuzzyClass::lower;
                }
                if (c >= 'A' && c <= 'Z') {
                    return FuzzyClass::upper;
                }
                if (c >= '0' && c <= '9') {
                    return FuzzyClass::digit;
                }
                return FuzzyClass::separator;
            }
            if (unicode::is_upper(c)) {
                return FuzzyClass::upper;
            }
            if (unicode::is_lower(c) || is_alpha_fn(c)) {
                return FuzzyClass::lower;
            }
            if (is_digit_fn(c)) {
                return FuzzyClass::digit;
            }
            return is_alpha_fn(c) ? FuzzyClass::lower : FuzzyClass::separator;
        }

        SGCL_INLINE_HOT int fuzzy_bonus(FuzzyClass before, FuzzyClass here, bool first) noexcept {
            if (first) {
                return here == FuzzyClass::separator ? 0 : FuzzyStart;
            }
            if (here == FuzzyClass::separator) {
                return 0;
            }
            if (before == FuzzyClass::separator) {
                return FuzzyWord;
            }
            if ((before == FuzzyClass::lower && here == FuzzyClass::upper)
                || (before != FuzzyClass::digit && here == FuzzyClass::digit)) {
                return FuzzyCamel;
            }
            return 0;
        }

        // The pattern prepared: its keys, whether it is matched with case
        struct FuzzyPatternData;   // src/txt/fuzzy_state.h (the library's alone)
        struct FuzzyAccess;        // a pattern for one call (fuzzy_score, fuzzy_find)

        // The text taken apart once: each code point's key, its bonus and
        // the byte it starts at
        struct FuzzyText {
            std::vector<char32_t> keys;
            std::vector<int> bonus;
            std::vector<size_t> at;
        };

        // A buffer the thread keeps between calls let go once a call has
        // grown it past what the lent scratch of this module keeps
        // (LentKeep, detail/lent.h): kept at the size of the largest text
        // ever scored, one score of a 100 MB text held 1.6 GB on its thread
        // for the thread's life (the audit of 2026-10-09, txt-unicode 21)
        template<class T>
        void fuzzy_trim(std::vector<T>& v) noexcept {
            if (v.capacity() * sizeof(T) > LentKeep) {
                std::vector<T>().swap(v);
            }
        }

        SGCL_API void fuzzy_trim(FuzzyText& t) noexcept;

        // fuzzy_trim on a thread's buffers when the call that uses them ends
        template<class... B>
        struct FuzzyTrimmed {
            std::tuple<B&...> buffers;

            explicit FuzzyTrimmed(B&... b) noexcept
            : buffers(b...) {
            }

            FuzzyTrimmed(const FuzzyTrimmed&) = delete;
            FuzzyTrimmed& operator=(const FuzzyTrimmed&) = delete;

            ~FuzzyTrimmed() {
                std::apply([](auto&... b) { (fuzzy_trim(b), ...); }, buffers);
            }
        };

        SGCL_API void fuzzy_prepare(FuzzyText& t, std::string_view text, bool with_case, bool accents) noexcept;

        // Whether the keys of the pattern are a subsequence of the text's:
        // the cheap test before the alignment, and the leftmost placement
        SGCL_API bool fuzzy_subsequence(span<const char32_t> p, const FuzzyText& t, std::vector<size_t>* where) noexcept;

        // The best score of the pattern in the text, and with `trace` the
        // code points of a best placement. H[i][j]: the best of the first
        // i + 1 characters with the last of them at j; E: the best gap into
        // j, H[i - 1][k] less the gap's cost, carried along the row
        SGCL_API int fuzzy_align(span<const char32_t> p, const FuzzyText& t, std::vector<size_t>* trace) noexcept;
    }

    // A pattern prepared once and asked of many texts: the candidates of a
    // palette, the files of a picker. A handle of one word; nothing about it
    // changes, and any number of threads ask one at once.
    class fuzzy_pattern {
    public:
        // An empty pattern handle (DESIGN 782, 1028), not the empty pattern
        // (fuzzy_pattern(""), which scores 0 in any text): operator bool is
        // false and == compares, every other operation throws
        // std::logic_error ("sgcl::txt::fuzzy_pattern: an operation on an
        // empty handle (default-constructed)"). A pattern moved from is the
        // same pattern
        fuzzy_pattern() noexcept = default;

        SGCL_INLINE_HOT explicit fuzzy_pattern(const string& pattern, const fuzzy_options& o = {}) noexcept
        : _data(_built(pattern.as_string_view(), &pattern, o)) {
        }

        SGCL_API const string& pattern() const;

        // The score of the best placement of the pattern in the text, or
        // nothing when its characters are not all there in order; an empty
        // pattern scores 0 in any text. The text is only read, a
        // string_view (a string, a piece of one, a std::string, a literal
        // or a pointer up to its NUL)
        SGCL_API optional<int> score(string_view text) const;

        // The score and the positions: the byte of the text at which each
        // character of the pattern was matched
        SGCL_API optional<fuzzy_match> match(string_view text) const;

        // The indices of the candidates that match, the best first; of equal
        // scores the shorter text, then the earlier index. The candidates
        // are only read: any contiguous strings (a vector, a slice, a
        // dynamic_array, an array on the stack), as a span, or a list
        // written in the call
        SGCL_API vector<size_t> rank(span<const string> candidates) const;

        SGCL_INLINE_HOT vector<size_t> rank(std::initializer_list<string> candidates) const {
            return rank(span<const string>(candidates.begin(), candidates.size()));
        }

        // Whether the handle holds a pattern: false for an empty one
        // (default-constructed)
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_data);
        }

        // The same prepared pattern: a copy of it, not another pattern of
        // the same text (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const fuzzy_pattern& a, const fuzzy_pattern& b) noexcept {
            return a._data == b._data;
        }

    private:
        friend struct detail::FuzzyAccess;

        // `kept` is the pattern as the string pattern() gives (the caller's
        // object, shared); a pattern made for one call keeps none
        SGCL_API static tracked_ptr<const detail::FuzzyPatternData> _built(std::string_view pattern, const string* kept,
                                                                          const fuzzy_options& o) noexcept;

        SGCL_INLINE_HOT explicit fuzzy_pattern(tracked_ptr<const detail::FuzzyPatternData> d) noexcept
        : _data(std::move(d)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT fuzzy_pattern(sgcl::detail::FromWord, const tracked_ptr<const detail::FuzzyPatternData>& w) noexcept
        : _data(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::FuzzyPatternData>& _handle_word() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::FuzzyPatternData>& _handle_word() const noexcept {
            return _data;
        }

        tracked_ptr<const detail::FuzzyPatternData> _data;
    };

    // The one-line forms: a pattern asked of one text, both only read (the
    // pattern prepared for the call keeps no string of it)
    SGCL_API optional<int> fuzzy_score(string_view pattern, string_view text, const fuzzy_options& o = {}) noexcept;

    SGCL_API optional<fuzzy_match> fuzzy_find(string_view pattern, string_view text, const fuzzy_options& o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::fuzzy_options) == 2);
    static_assert(alignof(sgcl::txt::fuzzy_options) == 1);
    static_assert(sizeof(sgcl::txt::fuzzy_match) == 32);
    static_assert(alignof(sgcl::txt::fuzzy_match) == 8);
    static_assert(sizeof(sgcl::txt::fuzzy_pattern) == 8);
    static_assert(alignof(sgcl::txt::fuzzy_pattern) == 8);
}
#endif
// ABI layout end
