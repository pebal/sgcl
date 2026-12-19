//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/aliases.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace sgcl::inline v1 {
    namespace mixin {
        template<class Derived, class CharT, class Traits>
        class text;
    }

    namespace detail {
        // The bodies of utf8::valid and of the long runs of utf8::ascii_run,
        // sixteen bytes and more a step (src/core/text_simd.cpp): whether
        // the n bytes at p are UTF-8, and how many of them are ASCII
        SGCL_API bool utf8_valid(const char* p, size_t n) noexcept;
        SGCL_API size_t ascii_prefix(const char* p, size_t n) noexcept;
    }

    // utf8: the encoding of Unicode in bytes, as the functions of Go's
    // unicode/utf8: a code point decoded at a position, encoded into up to
    // four bytes, counted and validated over a string. The text of the
    // library is UTF-8 in char — a string is bytes, its size() counts
    // them — and these are the primitives its runes(), rune_count() and
    // the char32_t overloads of find and the rest stand on. Every
    // function is constexpr and takes the bytes as a std::string_view
    // (a string, a string_slice and a literal convert), keeping
    // nothing alive: it looks and returns.
    //
    // A byte that does not begin a valid sequence, a truncated sequence,
    // an overlong encoding, a surrogate or a value past U+10FFFF decodes
    // as one byte and the replacement character U+FFFD, as browsers and
    // Go do; nothing throws and nothing is rejected.
    struct utf8 {
        static constexpr char32_t replacement = U'�';   // what an invalid byte decodes as
        static constexpr size_t max_width = 4;               // the bytes of the longest encoding
        static constexpr char32_t max_code_point = U'\U0010FFFF';

        // Whether c is a Unicode scalar value: not a surrogate, not past the last code point
        SGCL_INLINE_HOT static constexpr bool valid(char32_t c) noexcept {
            return c <= max_code_point && (c < 0xD800 || c > 0xDFFF);
        }

        // Whether every sequence of s is valid: a check of sixteen bytes a
        // step by the nibble tables of Keiser and Lemire (2021) where the
        // processor has a table lookup (NEON; SSSE3 under the `wide` gate on
        // x86), and ASCII runs
        // a block at a time with sequences one by one elsewhere
        static constexpr bool valid(std::string_view s) noexcept {
            if (!std::is_constant_evaluated()) {
                return detail::utf8_valid(s.data(), s.size());
            }
            for (size_t i = 0; i < s.size();) {
                i += ascii_run(s, i);              // a byte under 128 is a sequence of its own
                if (i >= s.size()) {
                    break;
                }
                auto [c, n] = decode(s, i);
                if (c == replacement && n == 1 && !_is_encoded_replacement(s, i)) {
                    return false;
                }
                i += n;
            }
            return true;
        }

        // The bytes the encoding of c takes, 1 to 4; 0 when c is not a scalar value
        SGCL_INLINE_HOT static constexpr size_t width(char32_t c) noexcept {
            return !valid(c) ? 0 : c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        }

        // Whether b begins a sequence: an ASCII byte or a leading byte,
        // not a continuation byte (10xxxxxx)
        SGCL_INLINE_HOT static constexpr bool starts_rune(char b) noexcept {
            return (static_cast<unsigned char>(b) & 0xC0) != 0x80;
        }

    private:
        // The body of decode, defined before it so that a constant
        // expression finds it. With MarkIllFormed an ill-formed byte
        // decodes not as U+FFFD but as a value past every code point, one
        // for each byte, so that it maps to nothing and equals only the
        // same byte, while U+FFFD written out stays itself (equal_fold of
        // a text, a friend for this alone). The width is 1 either way.
        template<bool MarkIllFormed>
        static constexpr pair<char32_t, size_t> _decode(std::string_view s, size_t i) noexcept {
            if (i >= s.size()) {
                return {replacement, 0};
            }
            unsigned char c = static_cast<unsigned char>(s[i]);
            if constexpr (MarkIllFormed) {
                // equal_fold decodes where its ASCII loop stopped, at a
                // byte past ASCII on one side at least: the hint keeps the
                // ASCII return off the straight path, as it is unmarked
                if (c < 0x80) [[unlikely]] {
                    return {c, 1};
                }
            } else if (c < 0x80) {
                return {c, 1};
            }
            // The mark: the complement of the byte, past U+10FFFF and so
            // mapped to nothing by every table, one for each byte. It is
            // one instruction where the replacement is one as well
            const char32_t ill_formed = MarkIllFormed ? ~char32_t(c) : replacement;
            size_t n = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
            if (n == 0 || i + n > s.size()) {
                return {ill_formed, 1};
            }
            char32_t cp = c & (0xFF >> (n + 1));
            for (size_t k = 1; k < n; ++k) {
                unsigned char b = static_cast<unsigned char>(s[i + k]);
                if ((b & 0xC0) != 0x80) {
                    return {ill_formed, 1};
                }
                cp = (cp << 6) | (b & 0x3F);
            }
            if (width(cp) != n) {   // overlong, a surrogate, or past U+10FFFF
                return {ill_formed, 1};
            }
            return {cp, n};
        }

    public:
        // The code point at s[i] and the bytes it takes; {replacement, 1}
        // for a byte that is not the start of a valid sequence
        SGCL_INLINE_HOT static constexpr pair<char32_t, size_t> decode(std::string_view s, size_t i = 0) noexcept {
            return _decode<false>(s, i);
        }

        // The last code point of s[0, end) and the bytes it takes;
        // {replacement, 1} when the bytes before `end` are not a valid
        // sequence, {replacement, 0} for an empty range
        static constexpr pair<char32_t, size_t> decode_last(std::string_view s, size_t end = std::string_view::npos) noexcept {
            if (end > s.size()) {
                end = s.size();
            }
            if (end == 0) {
                return {replacement, 0};
            }
            size_t start = end - 1;
            for (size_t k = 0; k < max_width && start > 0 && !starts_rune(s[start]); ++k) {
                --start;
            }
            auto [c, n] = decode(s, start);
            if (start + n != end) {
                return {replacement, 1};
            }
            return {c, n};
        }

        // The encoding of c into out, which has room for max_width bytes;
        // the bytes written. A value that is not a scalar value is
        // encoded as the replacement character.
        static constexpr size_t encode(char32_t c, char* out) noexcept {
            if (!valid(c)) {
                c = replacement;
            }
            if (c < 0x80) {
                out[0] = char(c);
                return 1;
            }
            if (c < 0x800) {
                out[0] = char(0xC0 | (c >> 6));
                out[1] = char(0x80 | (c & 0x3F));
                return 2;
            }
            if (c < 0x10000) {
                out[0] = char(0xE0 | (c >> 12));
                out[1] = char(0x80 | ((c >> 6) & 0x3F));
                out[2] = char(0x80 | (c & 0x3F));
                return 3;
            }
            out[0] = char(0xF0 | (c >> 18));
            out[1] = char(0x80 | ((c >> 12) & 0x3F));
            out[2] = char(0x80 | ((c >> 6) & 0x3F));
            out[3] = char(0x80 | (c & 0x3F));
            return 4;
        }

        // The code points of s, each invalid byte one of them: what
        // rune_count() is on a string. A run of ASCII is a code point a
        // byte and is counted eight bytes at a time; what is left is
        // decoded one code point at a time, an invalid byte being one of
        // them, which is why the continuation bytes cannot simply be
        // counted out instead.
        static constexpr size_t count(std::string_view s) noexcept {
            size_t n = 0;
            for (size_t i = 0; i < s.size();) {
                size_t run = ascii_run(s, i);
                n += run;
                i += run;
                if (i < s.size()) {
                    i += decode(s, i).second;
                    ++n;
                }
            }
            return n;
        }

        // How many bytes from `at` are plain ASCII: under 32 bytes in
        // words inline, a longer run (its first eight ASCII) sixteen bytes
        // and more a step out of line. Most text is a long run of them, and for such a run the
        // questions the library asks about a character mostly have one
        // answer — two ASCII characters are always separate graphemes, a
        // run of Latin letters is one word, the case of one is a single
        // bit — so the callers walk the run in one step instead of one
        // step a character. The test for a byte over 127 is one mask
        // over a word of eight, which is no instruction a compiler would
        // not write by itself.
        static constexpr size_t ascii_run(std::string_view s, size_t at = 0) noexcept {
            if (at >= s.size()) {   // at or past the end, npos: no run (i + 8 would wrap and read before s)
                return 0;
            }
            size_t i = at;
            if (!std::is_constant_evaluated()) {
                // the first byte over 127 by the lowest flagged byte of a
                // word (little-endian); the tail as the last word again,
                // overlapping bytes already known to be ASCII, and a text
                // under eight bytes as two words of four: no byte loop
                // over a short name (bench_identifier marks, format five)
                constexpr uint64_t high = 0x8080808080808080ull;
                const char* p = s.data() + at;
                const size_t n = s.size() - at;
                if (n >= 8) {
                    uint64_t word;
                    std::memcpy(&word, p, 8);
                    if (n >= 32 && !(word & high)) {
                        return 8 + detail::ascii_prefix(p + 8, n - 8);
                    }
                    size_t k = 0;
                    for (; k + 8 <= n; k += 8) {
                        std::memcpy(&word, p + k, 8);
                        if (uint64_t m = word & high) {
                            return k + (size_t(std::countr_zero(m)) >> 3);
                        }
                    }
                    std::memcpy(&word, p + n - 8, 8);
                    const uint64_t m = word & high;
                    return m ? n - 8 + (size_t(std::countr_zero(m)) >> 3) : n;
                }
                if (n >= 4) {
                    constexpr uint32_t high4 = 0x80808080u;
                    uint32_t a, b;
                    std::memcpy(&a, p, 4);
                    std::memcpy(&b, p + n - 4, 4);
                    if (const uint32_t m = a & high4) {
                        return size_t(std::countr_zero(m)) >> 3;
                    }
                    const uint32_t m = b & high4;
                    return m ? n - 4 + (size_t(std::countr_zero(m)) >> 3) : n;
                }
            }
            while (i < s.size() && static_cast<unsigned char>(s[i]) < 0x80) {
                ++i;
            }
            return i - at;
        }

        SGCL_INLINE_HOT static constexpr bool all_ascii(std::string_view s) noexcept {
            return ascii_run(s) == s.size();
        }

        // The encoding of c as a small buffer with its length: what the
        // char32_t overloads of find and the rest search for
        struct encoded {
            char bytes[max_width] = {};
            size_t size = 0;

            SGCL_INLINE_HOT constexpr encoded(char32_t c) noexcept
            : size(encode(c, bytes)) {
            }

            SGCL_INLINE_HOT constexpr std::string_view view() const noexcept {
                return std::string_view(bytes, size);
            }

            SGCL_INLINE_HOT constexpr operator std::string_view() const noexcept {
                return view();
            }
        };

    private:
        template<class Derived, class CharT, class Traits>
        friend class mixin::text;

        // Whether the bytes at i are U+FFFD itself, which decodes as the
        // replacement while being valid
        SGCL_INLINE_HOT static constexpr bool _is_encoded_replacement(std::string_view s, size_t i) noexcept {
            return i + 3 <= s.size() && s[i] == char(0xEF) && s[i + 1] == char(0xBF) && s[i + 2] == char(0xBD);
        }
    };
}
