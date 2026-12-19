//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/core/family.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// A message of ICU's MessageFormat, version 1 — the syntax ICU4C and ICU4J
// read and the translation tools write (Crowdin, Lokalise, Weblate,
// FormatJS) — read once for a locale and written many times:
//
//     txt::message_format m(u8"{n, plural, one {# plik} few {# pliki} other {# plików}} w {dir}",
//                           txt::locale("pl"));
//     m.format(txt::object{{"n", 5}, {"dir", "src"}});      // "5 plików w src"
//
// The arguments are a txt::value: an object for names, a list for numbers
// ({0} {1}). An argument is written by its type: none (a number in the
// locale's way, anything else as text), number (integer, percent, currency,
// a pattern of DecimalFormat such as "#,##0.00", or a number skeleton such
// as "::compact-short"), date and time (short, medium, long, full, a
// skeleton "::yMMMd" or a pattern; the value milliseconds since 1970 in
// UTC, or RFC 3339 text with its offset; written by sgcl/time when the
// program includes sgcl/time/message_dates.h, and as the value's text when
// it does not), plural and selectordinal (offset:, =n, the CLDR categories, # for
// the number), and select. Apostrophes as ICU's default reads them: '' is
// one, an apostrophe before { } (and # inside a plural) quotes up to the
// next one, any other is a letter.
//
// What ICU answers is what this answers, ICU 78 the oracle of the tests.
// Where it does not follow: the types that need ICU's rule-based number
// formats (spellout, ordinal, duration) and the deprecated choice are
// refused by parse; a value of the wrong type is written as its text rather
// than failing the call; an argument nobody gave is written {name}, as ICU
// writes it.
namespace sgcl::inline v1::txt {
    class message_format;

    namespace detail {
        struct MessageData;
        struct MessageParser;

        // How sgcl/time writes the date and time arguments: a pattern
        // resolved once from the style (0 short ... 3 full, -1 a skeleton
        // or a pattern of the text), then a value written in it
        struct MessageDates {
            std::string (*resolve)(const locale& l, bool time, int style, std::string_view text);
            bool (*write)(std::string& out, const value& v, const locale& l, std::string_view pattern);
        };

        SGCL_API std::atomic<const MessageDates*>& message_dates() noexcept;
    }

    // Where a message stopped being one: the byte, and why
    class SGCL_TYPE_VISIBLE message_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT message_error(size_t offset, const char* reason) noexcept
        : _offset(offset)
        , _reason(reason) {
        }

        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT string message() const noexcept {
            return string(_reason);
        }

    private:
        size_t _offset;
        const char* _reason;
    };

    class message_format {
    public:
        // The empty message: it writes nothing
        message_format() noexcept = default;

        // A message read from outside the program (a catalog, a file): the
        // message, or where and why it is not one
        SGCL_API static expected<message_format, message_error> parse(const string& pattern, const locale& l) noexcept;

        // The message a literal of the program spells: parse's value, or
        // bad_expected_access<message_error> (DESIGN 234)
        explicit message_format(const string& pattern, const locale& l)
        : message_format(parse(pattern, l).value()) {
        }

        // The message with the arguments: an object (by name) or a list
        // (by number)
        SGCL_API string format(const value& args) const noexcept;

        SGCL_API locale where() const noexcept;

        SGCL_API string pattern() const noexcept;

        // The same message: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const message_format& a, const message_format& b) noexcept {
            return a._data == b._data;
        }

    private:
        tracked_ptr<const detail::MessageData> _data;

        friend struct detail::MessageParser;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT message_format(sgcl::detail::FromWord, const tracked_ptr<const detail::MessageData>& w) noexcept
        : _data(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::MessageData>& _handle_word() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::MessageData>& _handle_word() const noexcept {
            return _data;
        }

    };

    // The one-line form: read and write once
    SGCL_API expected<string, message_error> format_message(const string& pattern, const locale& l, const value& args) noexcept;

    namespace detail {
        enum MfOp : uint8_t {
            MfText,    // a: offset, b: length into the text
            MfPound,   // # of the nearest plural
            MfArg,
        };

        enum MfType : uint8_t {
            MtNone, MtNumber, MtDate, MtTime, MtPlural, MtOrdinal, MtSelect,
        };

        struct MfNode {
            uint8_t op = MfText;
            uint8_t type = MtNone;
            uint32_t a = 0, b = 0;           // text, or the argument's name (offset, length)
            int64_t number = -1;             // a numbered argument
            uint32_t name = 0;               // the index of its name among the names
            uint32_t first = 0, count = 0;   // plural, select: the cases; number: its format; date: its pattern
            double offset = 0;
        };

        struct MfCase {
            bool exact = false;              // =value
            double value = 0;
            uint32_t key = 0, key_size = 0;  // the keyword, in the text
            uint32_t first = 0, count = 0;   // its message: nodes
        };

        // A number argument's format: the locale's way through number_format,
        // or a pattern of its own (prefix, suffix and the core in number_format)
        struct MfNumber {
            number_format format;
            number_format symbols;           // a pattern with ¤: the currency's format, for its symbol
            int scale = 0;                   // a power of ten the value is multiplied by
            bool own = false;                // a DecimalFormat pattern: the affixes below
            bool own_negative = false;
            std::string prefix, suffix, negative_prefix, negative_suffix;   // \1 minus \2 plus \3 percent \4 per mille \5 currency
            // a pattern with an exponent: the mantissa's integer digits
            // (fewest, most: more than the fewest groups the exponent by
            // the most), its fraction digits, the exponent's digits
            bool scientific = false;
            bool exponent_plus = false;
            int min_int = 1, max_int = 1, min_frac = 0, max_frac = 0, exponent_digits = 1;
        };

        // x rounded half to even to sig significant digits
        SGCL_API void mf_round(cldr::Decimal& x, int sig) noexcept;

        inline int mf_floor_div(int a, int b) noexcept {
            return a >= 0 ? a / b : -((-a + b - 1) / b);
        }

        struct MessageData;   // src/txt/message_format_state.h (the library's alone)

        // A message of text read where it lies (a fuzzer's buffer), keep the
        // library's string of it the message holds; the reader itself is the
        // library's (detail::MessageReader, src/txt/message_format_state.h)
        struct MessageParser {
            SGCL_API static expected<message_format, message_error> make(std::string_view text, const string& keep,
                                                                         const locale& l) noexcept;
        };

        // Pattern_White_Space and Pattern_Syntax (UAX #31): what ends a name
        SGCL_API bool mf_white(char32_t c) noexcept;

        SGCL_API bool mf_syntax(char32_t c) noexcept;

        // the code point at i and its length (a bad byte is one of its own)
        SGCL_API char32_t mf_decode(std::string_view s, size_t i, size_t& len) noexcept;

        SGCL_API bool mf_same_word(std::string_view a, const char* b) noexcept;

        // A number skeleton of ICU ("::currency/EUR compact-short .00"),
        // the stems that number_options holds; false on any other
        SGCL_API bool mf_skeleton(std::string_view text, const locale& l, MfNumber& out) noexcept;

        // A pattern of DecimalFormat ("#,##0.00", "0.###E0", "#%", "¤#,##0.00;(¤#)")
        SGCL_API bool mf_decimal_pattern(std::string_view text, const locale& l, MfNumber& out) noexcept;

        //----------------------------------------------------------------
        //----------------------------------------------------------------
        // Number skeletons and DecimalFormat patterns
        //----------------------------------------------------------------

        // .00 .0# .## .00+ (fraction digits), @@@ @@# @@+ (significant digits)
        SGCL_API bool mf_precision(std::string_view t, number_options& o) noexcept;

        SGCL_API bool mf_skeleton(std::string_view text, const locale& l, MfNumber& out) noexcept;

        SGCL_API bool mf_decimal_pattern(std::string_view text, const locale& l, MfNumber& out) noexcept;
    }

    // the message of text read where it lies (a fuzzer's buffer), keep the
    // library's string of it the message holds

    SGCL_API expected<string, message_error> format_message(const string& pattern, const locale& l,
                                                          const value& args) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::message_error) == 16);
    static_assert(alignof(sgcl::txt::message_error) == 8);
    static_assert(sizeof(sgcl::txt::message_format) == 8);
    static_assert(alignof(sgcl::txt::message_format) == 8);
}
#endif
// ABI layout end
