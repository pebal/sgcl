//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Numbers, amounts and percents read back as a locale writes them — the
// inverse of number_format: "1 234,56" in Polish, "1.234,56 €" in German,
// "12,5 %" — strictly: the locale's digits (or ASCII ones), its decimal
// separator and no other, its grouping separators only where its groups
// put them, its signs and its pattern's affixes. Lenient only where a
// person cannot see the difference: any of the space, the no-break space
// (U+00A0), the narrow no-break space (U+202F), the thin and the figure
// space stands for any other, as a separator of groups and around a sign,
// a percent or a currency, and may be left out between a number and its
// symbol; the minus may be the ASCII hyphen or U+2212. Written from LDML
// Part 3 (Numbers) and the patterns number_format writes by.
namespace sgcl::inline v1::txt {
    // Why a text is not a number of the locale: a sentence and its byte
    class SGCL_TYPE_VISIBLE number_parse_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT number_parse_error(const string& message, size_t offset) noexcept
        : _message(message)
        , _offset(offset) {
        }

        // lint-rules-grep: ok the library composes _message from a literal of the parser and a byte offset alone
        // (src/txt/number_parse.cpp, parse_decimal_text; why and fault are set only from literals): no byte of the text
        // reaches it
        SGCL_INLINE_HOT string message() const noexcept {
            return _message;
        }

        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT friend bool operator==(const number_parse_error& a, const number_parse_error& b) noexcept {
            return a._offset == b._offset && a._message == b._message;
        }

    private:
        string _message;
        size_t _offset;
    };

    // An amount read: the number as exact decimal text ("-1234.56"), the
    // currency it was written with
    struct parsed_amount {
        string number;
        txt::currency currency;
    };

    namespace detail::cldr {
        // The spaces that stand for one another
        SGCL_INLINE_HOT bool parse_space(char32_t c) noexcept {
            return c == U' ' || c == U' ' || c == U' ' || c == U' ' || c == U' ';
        }

        // The reader over one text and one format
        // The symbols of every currency in a locale (CLDR's, the ones the
        // code is not), each with its currency, in two orders: by the first
        // byte, for a symbol before the number, and by the last, for one
        // after it. Made once for a locale on a thread and kept while the
        // thread parses in that locale: walking the ~300 currencies of the
        // table at every call cost 8 us an amount (ICU: 0.9 us)
        struct CurrencySymbolIndex {
            struct Entry {
                std::string_view text;
                currency what;
            };

            uint16_t locale = UINT16_MAX;
            std::vector<Entry> by_first, by_last;   // plain memory: texts of the static tables, values
            uint16_t first_at[257] = {}, last_at[257] = {};

            SGCL_API static const CurrencySymbolIndex& of(uint16_t index);

        private:
            SGCL_API void _build(uint16_t index);
        };

        class NumberParser {
        public:
            SGCL_API NumberParser(const number_format& f, std::string_view text) noexcept;

            // The number as exact decimal text, and the currency when the
            // format is one of currencies
            SGCL_API bool read(std::string& decimal, currency& found) noexcept;

            const char* why() const noexcept {
                return _why;
            }

            size_t at() const noexcept {
                return _at;
            }

        private:
            SGCL_API bool _fail(const char* why, size_t at) noexcept;

            SGCL_API void _skip_space(size_t& a, size_t b) const noexcept;

            SGCL_API void _skip_space_back(size_t a, size_t& b) const noexcept;

            // a sign at a: the locale's, or the ASCII one (for the minus also
            // U+2212)
            SGCL_API bool _sign_at(size_t& a, std::string_view symbol, std::string_view ascii) const noexcept;

            SGCL_API bool _sign_before(size_t a, size_t& b, std::string_view symbol, std::string_view ascii) const noexcept;

            // A currency's token at a, forwards: the format's currency by its
            // symbol, narrow symbol or code, any code of ISO 4217, then the
            // symbol of any currency in this locale; the longest that matches
            SGCL_API bool _currency_front(size_t& a, size_t b, currency& out) const noexcept;

            SGCL_API bool _currency_back(size_t a, size_t& b, currency& out) const noexcept;

            static bool _letter(uint8_t c) noexcept {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            }

            SGCL_API static bool _is_code(std::string_view s) noexcept;

            // the texts the format's own currency is written by, its symbol
            // and its narrow symbol (the others: CurrencySymbolIndex)
            template<class F>
            void _own_currency_texts(F&& f) const noexcept {
                uint16_t index = NumberAccess::index(_f);
                const currency& own = NumberAccess::currency(_f);
                if (own) {
                    f(currency_text(own, index, false).text, own);
                    f(currency_text(own, index, true).text, own);
                }
            }

            // An affix of the pattern at the front of [a, b): its symbols
            // matched as they are (a sign, a percent, a currency's token), a
            // space by any space or none
            SGCL_API bool _affix_front(std::string_view affix, size_t& a, size_t b, currency& c, bool& had) const noexcept;

            SGCL_API bool _affix_back(std::string_view affix, size_t a, size_t& b, currency& c, bool& had) const noexcept;

            // a digit of the locale's system or of ASCII at i: its value
            SGCL_API int _digit(size_t i, size_t& width) const noexcept;

            SGCL_API bool _group_at(size_t i, size_t b, size_t& width) const noexcept;

            // [a, b) a number: digits in groups, a decimal separator and
            // digits, an exponent in the scientific style; the infinity and
            // the NaN of the locale
            SGCL_API bool _number(size_t a, size_t b, std::string& out, const char*& fault, size_t& fault_at) const noexcept;

        public:
            // digits and a point, no zeros that say nothing: "1234.5", "0.05", "0"
            SGCL_API static std::string canonical(std::string integer, std::string fraction, long long exponent);

        private:
            const number_format& _f;
            std::string_view _s;
            bool _currency = false;
            std::string_view _decimal, _group, _digits;
            uint16_t _g1 = 3, _g2 = 3;
            const char* _why = nullptr;
            size_t _at = 0;
        };

        SGCL_API expected<std::string, number_parse_error> parse_decimal_text(std::string_view text, const number_format& f,
                                                                            currency* found) noexcept;

        SGCL_API double double_of_decimal(const std::string& d) noexcept;
    }

    // A number as the locale writes it, read back into a double:
    // parse_number("1 234,56", txt::locale("pl")) is 1234.56; the options'
    // style says which form — decimal, percent ("12,5 %" is 0.125), per mille,
    // scientific ("1,2E3"), currency (the symbol or code required)
    SGCL_API expected<double, number_parse_error> parse_number(string_view text, const locale& l = {},
                                                            const number_options& o = {}) noexcept;

    // The same, the number exact: its decimal text, "-1234.56", what a
    // decimal type or a database takes
    SGCL_API expected<string, number_parse_error> parse_decimal(string_view text, const locale& l = {},
                                                             const number_options& o = {}) noexcept;

    // A percent as the locale writes it: "12,5 %" in Polish, "12.5%" in
    // English, is 0.125
    SGCL_API expected<double, number_parse_error> parse_percent(string_view text, const locale& l = {}) noexcept;

    // An amount as the locale writes it: "1 234,56 zł", "12,50 PLN",
    // "1.234,56 €" in German; the number exact and the currency by its
    // symbol, narrow symbol or code (the options' currency, the locale's,
    // any of ISO 4217 by its code, any by its symbol in this locale)
    SGCL_API expected<parsed_amount, number_parse_error> parse_currency(string_view text, const locale& l = {},
                                                                     const number_options& o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::number_parse_error) == 16);
    static_assert(alignof(sgcl::txt::number_parse_error) == 8);
    static_assert(sizeof(sgcl::txt::parsed_amount) == 16);
    static_assert(alignof(sgcl::txt::parsed_amount) == 8);
}
#endif
// ABI layout end
