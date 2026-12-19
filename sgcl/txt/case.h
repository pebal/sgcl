//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/bytes.h>   // copy_bytes

// The conditional rules ask for the combining class, and the result is
// built as normalize builds one, so this header stands on that one
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/tables.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/detail/case_tables.h>
#include <sgcl/txt/locale.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// The case of a text, where core has the case of a code point. Three
// things happen here that cannot happen one code point at a time: a
// letter may become two ("straße" is "STRASSE"), a letter may depend on
// what stands around it (a Greek sigma at the end of a word is written
// differently), and a letter may depend on the language (in Turkish an i
// keeps its dot when it grows, and an I loses one it never had).
namespace sgcl::inline v1::txt {
    namespace detail {
        SGCL_INLINE_HOT constexpr bool is_cased(char32_t c) noexcept {
            return in_set(c, case_tables::Cased);
        }

        SGCL_INLINE_HOT constexpr bool is_case_ignorable(char32_t c) noexcept {
            return in_set(c, case_tables::CaseIgnorable);
        }

        SGCL_INLINE_HOT constexpr bool is_soft_dotted(char32_t c) noexcept {
            return in_set(c, case_tables::SoftDotted);
        }

        // The full mapping of one code point, or nothing when the simple
        // one core has is the whole of it
        SGCL_INLINE_HOT constexpr Decomposition full_of(char32_t c, const DecompTable& table) noexcept {
            return decomposition_of(c, table);
        }

        template<class Buffer>
        void append(Buffer& out, Decomposition d) noexcept(noexcept(out.push_back(char32_t()))) {
            for (size_t i = 0; i < d.size; ++i) {
                char32_t x = d.units[i];
                if (x >= 0xD800 && x < 0xDC00 && i + 1 < d.size) {
                    x = 0x10000 + ((x - 0xD800) << 10) + (d.units[i + 1] - 0xDC00);
                    ++i;
                }
                out.push_back(x);
            }
        }

        // Final_Sigma: a cased letter before, none after, and what may
        // stand between is what the case mappings ignore
        SGCL_API bool final_sigma(std::string_view text, size_t at, size_t after) noexcept;

        // More_Above: a mark above follows, before any starter
        SGCL_API bool more_above(std::string_view text, size_t after) noexcept;

        // After_Soft_Dotted: the last letter with a dot of its own had
        // nothing above it since
        SGCL_API bool after_soft_dotted(std::string_view text, size_t at) noexcept;

        // After_I: the last letter before, marks aside, is an I —
        // the condition the Turkish rules are written with, and not the
        // same as a letter with a dot of its own
        SGCL_API bool after_I(std::string_view text, size_t at) noexcept;

        // Before_Dot: a combining dot above follows, before any other
        // mark at that height
        SGCL_API bool before_dot(std::string_view text, size_t after) noexcept;

        enum class Casing { lower, upper, title };

        // One code point into the buffer, with the rules that depend on
        // the language and on what stands around it
        SGCL_API void case_one(CodePoints& out, std::string_view text, size_t at, size_t after,
                             char32_t c, Casing to, locale where) noexcept;

        // Latin text has no mapping that changes its length, none that
        // depends on what stands around it, and none that the root
        // locale spells its own way, so the whole apparatus above is a
        // shift of one bit — and the code points never have to become a
        // vector and go back to bytes again. Turkish, Azerbaijani and
        // Lithuanian are not the root locale and do not come this way:
        // they spell an i of their own.
        //
        // Written straight into the result's object from the first letter
        // that changes (close-txt T13: a std::string copy then the managed
        // one was 2 bytes a byte); a text with none is returned as it is.
        template<char Lo, char Hi, int By>
        string ascii_cased(const string& text) noexcept {
            auto v = text.as_string_view();
            size_t first = 0;
            while (first < v.size() && uint8_t(uint8_t(v[first]) - uint8_t(Lo)) > uint8_t(Hi - Lo)) {
                ++first;
            }
            if (first == v.size()) {
                return text;
            }
            return sgcl::detail::StringAccess::filled<string>(v.size(), [&](char* out) noexcept {
                sgcl::detail::copy_bytes(out, v.data(), first);
                // Without a branch: see string::_ascii_cased — one here
                // costs twelve times what the work does
                for (size_t i = first; i < v.size(); ++i) {
                    char c = v[i];
                    bool letter = uint8_t(uint8_t(c) - uint8_t(Lo)) <= uint8_t(Hi - Lo);
                    out[i] = char(int(c) + (letter ? By : 0));
                }
            });
        }

        // The loop over the code points out of line, in a frame of its
        // own: inlined here, it shared its registers with the string being
        // returned, and once the loop could not throw the compiler kept
        // that pointer in a register and put a constant of the decoder
        // back into the loop — lower case measured 2% slower so. Called
        // once per text, the call costs nothing anybody can measure.
        template<class F>
        SGCL_NOINLINE void cased_points(std::string_view v, CodePoints& out, F& each) noexcept(noexcept(each(v, out))) {
            each(v, out);
        }

        template<class F>
        SGCL_INLINE_HOT string cased_text(std::string_view v, F&& each) {
            Lent<CodePoints> out;
            out->reserve(v.size());
            cased_points(v, *out, each);
            return encoded(*out);
        }
    }

    // The text in lower case, by the full mappings: a letter may become
    // two, the Greek sigma at the end of a word is written its own way,
    // and the three languages that spell an i differently are told by the
    // locale. A text that changes in no letter comes back as itself.
    SGCL_API string to_lower_full(const string& text, locale where = {});

    SGCL_API string to_upper_full(const string& text, locale where = {});

    // The first letter of every word in title case and the rest of it in
    // lower case. The words are the ones UAX #29 finds ([segment]), so
    // "don't" is one word and its apostrophe does not start a new letter
    SGCL_API string to_title(string_view text, locale where = {});

    // The text folded for comparison: not a case of its own and not for
    // showing, only for asking whether two texts are the same word. The
    // full folding, so "straße" and "STRASSE" fold alike
    SGCL_API string fold_case(const string& text);

    // Whether two texts are the same word but for their case. core's
    // equal_fold compares one code point to one, which is enough for most
    // texts and wrong for ß against SS. The texts are only read: two of
    // ASCII compared letter by letter, any other folded into code points
    // lent by the thread, nothing allocated for either
    SGCL_API bool equal_fold_full(string_view a, string_view b) noexcept;
}
