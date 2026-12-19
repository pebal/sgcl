//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/unicode_tables.h>

#include <concepts>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1 {
    namespace detail {
        template<class R>
        constexpr char32_t unicode_searched(char32_t c, const R* table, size_t n) noexcept {
            size_t lo = 0, hi = n;
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                const auto& r = table[mid];
                if (c < r.lo) {
                    hi = mid;
                } else if (c > r.hi) {
                    lo = mid + 1;
                } else {
                    return (c - r.lo) % r.stride == 0 ? char32_t(int32_t(c) + r.delta) : c;
                }
            }
            return c;
        }

        // The code point the table maps c of the Basic Multilingual Plane
        // to: the block of c in the index, the delta in the block, and the
        // sum in sixteen bits (no simple mapping leaves the plane) — two
        // loads and no branch
        SGCL_INLINE_HOT constexpr char32_t unicode_plane_mapped(char32_t c, const CaseTable& table) noexcept {
            constexpr char32_t Within = (char32_t(1) << CaseShift) - 1;
            return char16_t(c + table.deltas[(char32_t(table.index[c >> CaseShift]) << CaseShift) | (c & Within)]);
        }

        // The code point a table maps c to, or c itself: the plane through
        // its two-stage table, the rest (rare: Deseret, Adlam, ...) by a
        // search of the ranges, as is anything past U+10FFFF, which no
        // range holds
        SGCL_INLINE_HOT constexpr char32_t unicode_mapped(char32_t c, const CaseTable& table) noexcept {
            return c < 0x10000 ? unicode_plane_mapped(c, table) : unicode_searched(c, table.high, table.high_size);
        }

        // The bodies behind unicode's names; the names themselves are the
        // objects below, so that a narrow argument can be refused
        struct UnicodeFn {
            SGCL_INLINE_HOT static constexpr char32_t to_lower(char32_t c) noexcept {
                return unicode_mapped(c, unicode_tables::ToLower);
            }

            SGCL_INLINE_HOT static constexpr char32_t to_upper(char32_t c) noexcept {
                return unicode_mapped(c, unicode_tables::ToUpper);
            }

            SGCL_INLINE_HOT static constexpr bool is_upper(char32_t c) noexcept {
                return to_lower(c) != c;
            }

            SGCL_INLINE_HOT static constexpr bool is_lower(char32_t c) noexcept {
                return to_upper(c) != c;
            }

            // The simple case folding (CaseFolding.txt, C and S): equal,
            // or the same lower, or the same upper — except U+0130 İ and
            // U+0131 ı, whose simple mappings reach i and I but which the
            // folding leaves equal to themselves alone (only the Turkish
            // T entries join them, and Go's EqualFold does not). Taken by
            // their mappings, "admın" was equal to "ADMIN", the classic
            // spoof of a name compared without case (the audit of
            // 2026-10-09, core-containers 2; DESIGN 540, decision 2).
            // Four pairs the folding joins share neither a lower nor an
            // upper: ϑ U+03D1 and ϴ U+03F4 (both fold to θ), U+0390 and
            // U+1FD3, U+03B0 and U+1FE3, U+FB05 and U+FB06 (S entries);
            // they are asked last, past the mappings, and only of two
            // code points from U+0390 on, so ASCII and every letter the
            // mappings settle cost what they did (the owner's ruling of
            // 2026-10-10: as Go's EqualFold).
            SGCL_INLINE_HOT static constexpr bool equal_fold(char32_t a, char32_t b) noexcept {
                return a == b
                    || ((a | 1) != 0x131 && (b | 1) != 0x131
                        && (to_lower(a) == to_lower(b) || to_upper(a) == to_upper(b)
                            || (a >= 0x390 && b >= 0x390 && folded_apart(a) != 0
                                && folded_apart(a) == folded_apart(b))));
            }

            // Which of the four pairs above c is of, or 0
            SGCL_INLINE_HOT static constexpr uint32_t folded_apart(char32_t c) noexcept {
                switch (c) {
                    case 0x03D1:
                    case 0x03F4:
                        return 1;
                    case 0x0390:
                    case 0x1FD3:
                        return 2;
                    case 0x03B0:
                    case 0x1FE3:
                        return 3;
                    case 0xFB05:
                    case 0xFB06:
                        return 4;
                    default:
                        return 0;
                }
            }

            SGCL_INLINE_HOT static constexpr bool is_space(char32_t c) noexcept {
                if (c < 0x80) {
                    return c == U' ' || (c >= U'\t' && c <= U'\r');
                }
                return c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
            }
        };

        // A question about a code point as an object, not a function: an
        // object refuses a narrow argument with a deleted operator() and
        // is still passable as a predicate (runes().count_of(
        // unicode::is_upper)), which a name with deleted overloads is not
        // — deducing a template argument from an overload set of more
        // than one candidate is ill-formed, and a deleted candidate is a
        // candidate. Empty and trivially copyable: it is passed by value.
        template<auto F>
        struct CodePointFn {
            template<class... T> requires (std::same_as<T, char32_t> && ...)
            SGCL_INLINE_HOT constexpr auto operator()(T... c) const noexcept {
                return F(c...);
            }

            // A char is a byte of UTF-8, not a code point: is_space(s[0])
            // on a no-break space asked about 0xC2 and answered no, and
            // to_lower(s[0]) gave 0xFFFFFFC2. An int is no character
            // either: 'ż' in a UTF-8 source is a multi-character literal.
            // Write s.decode(i).first, a rune of s.runes(), or U'ż'.
            template<class... T> requires (!(std::same_as<T, char32_t> && ...))
            constexpr auto operator()(T...) const noexcept = delete;
        };
    }

    // unicode: the properties of a code point the text of the library
    // needs — the simple case mappings (one code point to one, what Go's
    // unicode.ToLower and Java's Character.toLowerCase do; the full
    // mappings that change the length, ß to SS, and the ones that depend
    // on a language are not here) and the White_Space property. The
    // tables (detail/unicode_tables.h) are generated by
    // tools/unicode_tables.py from the Unicode version named there; the
    // Basic Multilingual Plane, ASCII included, is two loads of a
    // two-stage table, the planes above a search.
    //
    // The six names are constexpr objects, not functions: each takes a
    // char32_t and refuses everything else, a char or an int included
    // (detail::CodePointFn), and each is passable where a predicate is
    // asked for.
    struct unicode {
        static constexpr const char* version = detail::UnicodeVersion;

        static constexpr detail::CodePointFn<detail::UnicodeFn::to_lower> to_lower {};
        static constexpr detail::CodePointFn<detail::UnicodeFn::to_upper> to_upper {};

        // Whether c has a lower (upper) case form other than itself
        static constexpr detail::CodePointFn<detail::UnicodeFn::is_upper> is_upper {};
        static constexpr detail::CodePointFn<detail::UnicodeFn::is_lower> is_lower {};

        // Whether two code points are the same letter in either case: the
        // simple case folding, what equal_fold on a string compares by;
        // the Turkish İ and ı are equal only to themselves
        static constexpr detail::CodePointFn<detail::UnicodeFn::equal_fold> equal_fold {};

        // The White_Space property: the six of the C locale, U+0085,
        // U+00A0, U+1680, U+2000 to U+200A, U+2028, U+2029, U+202F,
        // U+205F, U+3000 — what trim() and fields() skip
        static constexpr detail::CodePointFn<detail::UnicodeFn::is_space> is_space {};
    };
}
