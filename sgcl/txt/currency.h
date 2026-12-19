//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/plural.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// A currency: the code of ISO 4217 in two bytes, with what CLDR says of it —
// how many digits an amount has (two; none for the yen; three for the
// Kuwaiti dinar), how cash is rounded (Swiss francs to 0.05), and what a
// locale writes for it ("zł" in Polish, "PLN" in English, "$" for dollars
// in a narrow space).
namespace sgcl::inline v1::txt {
    class currency;

    namespace detail::cldr {
        struct CurrencyAccess;
        SGCL_API string currency_symbol(const currency& c, uint16_t locale_index, bool narrow);
        SGCL_API string currency_name(const currency& c, const locale& in, uint32_t form);
    }

    class currency {
    public:
        constexpr currency() noexcept = default;

        // A code of three ASCII letters, in any case; anything else
        // throws bad_expected_access<code_error> (parse's error): a code
        // the program itself writes
        explicit currency(string_view code)
        : currency(parse(code).value()) {
        }

        // A null pointer is no text: refused where it is written, which a
        // string_view would take in C++20 and read as undefined (DESIGN 962 Q2)
        currency(std::nullptr_t) = delete;

        // A code read from outside the program: three ASCII letters in
        // any case, "pln" is PLN; a code ISO 4217 does not list is still a
        // currency, with two digits and its code for a symbol
        static expected<currency, code_error> parse(string_view code) noexcept {
            return _parse(code);
        }

        // The currency of a locale's region today, the region filled from
        // the likely subtags when the locale has none: "pl" is PLN,
        // "de-CH" CHF, "en" USD; no currency for a region without one
        SGCL_API static currency of(const locale& l) noexcept;

        constexpr bool operator==(const currency&) const noexcept = default;

        SGCL_INLINE_HOT constexpr explicit operator bool() const noexcept {
            return _code != 0;
        }

        // The code, "PLN"; empty for no currency
        SGCL_API string code() const;

        // The digits of an amount (CLDR's currencyData; two for a currency
        // it does not list)
        int digits() const noexcept {
            return _info() & 15;
        }

        // The digits of an amount paid in cash: the Hungarian forint has
        // two, and none in cash
        int cash_digits() const noexcept {
            return (_info() >> 4) & 15;
        }

        // The step cash is rounded to, in units of the last cash digit:
        // 5 for the Swiss franc (0.05), 0 for none
        int cash_increment() const noexcept {
            return _info() >> 8;
        }

        // What the locale writes for the currency: "zł" in pl, "PLN" in
        // en, "US$" in pl for dollars; the code where it has no symbol
        string symbol(const locale& l) const {
            return string(detail::cldr::currency_symbol(*this, detail::cldr::locale_index(l), false));
        }

        // The narrow symbol, where a reader knows from the context which
        // dollar is meant: "$", "zł"; the symbol where there is none
        string narrow_symbol(const locale& l) const {
            return string(detail::cldr::currency_symbol(*this, detail::cldr::locale_index(l), true));
        }

        // The currency's name in the language of in, from in's display
        // names (sgcl/txt/names/<in>.h): "złoty polski"; the code where they
        // are not included
        string display_name(const locale& in) const {
            return detail::cldr::currency_name(*this, in, 0);
        }

        // Its name in a plural form, as it follows a number: "złotych" for
        // many; the form other where the language has no name of that form
        string display_name(const locale& in, plural p) const {
            return detail::cldr::currency_name(*this, in, 1 + uint32_t(p));
        }

    private:
        friend struct detail::cldr::CurrencyAccess;

        // the reading itself, of text where it lies (CurrencyAccess::parse)
        SGCL_API static expected<currency, code_error> _parse(std::string_view s) noexcept;

        static constexpr uint16_t _pack(std::string_view s) noexcept {
            if (s.size() != 3) {
                return 0;
            }
            uint16_t v = 0;
            for (char c : s) {
                if (c >= 'a' && c <= 'z') {
                    c = char(c - 32);
                }
                if (c < 'A' || c > 'Z') {
                    return 0;
                }
                v = uint16_t((v << 5) | (c - 'A' + 1));
            }
            return v;
        }

        SGCL_API size_t _text(char* out) const noexcept;

        SGCL_API uint16_t _info() const noexcept;

        uint16_t _code = 0;
    };

    namespace detail::cldr {
        struct CurrencyAccess {
            // a code where it lies (a fuzzer's buffer): what parse reads
            static expected<currency, code_error> parse(std::string_view s) noexcept {
                return currency::_parse(s);
            }

            SGCL_INLINE_HOT static constexpr uint16_t packed(const currency& c) noexcept {
                return c._code;
            }

            // the currency of a packed code (CurrencyCodes)
            SGCL_INLINE_HOT static constexpr currency make(uint16_t packed) noexcept {
                currency c;
                c._code = packed;
                return c;
            }

            SGCL_INLINE_HOT static size_t text(const currency& c, char* out) noexcept {
                return c._text(out);
            }

            SGCL_INLINE_HOT static uint16_t info(const currency& c) noexcept {
                return c._info();
            }
        };

        // A symbol as the formatter needs it: the text, and whether its
        // first and last characters are letters, which currencySpacing
        // asks (bit 0 the last, bit 1 the first)
        struct CurrencyText {
            std::string_view text;
            uint8_t spacing = 3;
        };

        SGCL_API uint32_t symbol_entry(uint32_t run, uint16_t code_index) noexcept;

        // The run of a locale and then of its base; UINT32_MAX when
        // neither names the currency
        SGCL_API uint32_t locale_symbol(const uint32_t* runs, uint16_t locale_index, uint16_t code_index) noexcept;

        SGCL_API CurrencyText currency_text(const currency& c, uint16_t locale_index, bool narrow) noexcept;

        SGCL_API string currency_symbol(const currency& c, uint16_t locale_index, bool narrow);
    }

    namespace detail::cldr {
        // The name of a form (0 the name, 1 + a category), else of the form
        // other, else the name, else the code
        SGCL_API string currency_name(const currency& c, const locale& in, uint32_t form);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::currency) == 2);
    static_assert(alignof(sgcl::txt::currency) == 2);
}
#endif
// ABI layout end
