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
#include <sgcl/core/rounding.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/detail/cldr_numbers.h>
#include <sgcl/txt/locale.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

// Numbers as a locale writes them (LDML Part 3): its digits, its decimal
// separator and grouping ("1 234 567,891" in Polish, "12,34,567.5" in
// Hindi), percent, scientific notation, the compact forms ("1,2 mln",
// "1.2 million") and amounts of a currency ("12,50 zł", "PLN 12.50",
// "(€3.46)"). The data is CLDR's, every locale's, resolved when the tables
// were generated (detail/cldr_numbers.h).
//
// A number is formatted from its decimal digits: an integer exactly, a
// double from its shortest digits (2.675 is 2.675 and rounds to 2.68 at two
// digits, as ICU rounds it, where its binary value would give 2.67), a
// decimal text exactly to 200 significant digits. Rounding is half to even
// unless asked otherwise.
namespace sgcl::inline v1::txt {
    enum class number_style : uint8_t {
        decimal,            // 1,234.568
        percent,            // 12%: the value times 100
        permille,           // 12‰: the value times 1000
        scientific,         // 1.234E3
        compact,            // 1.2K, 1,2 tys.
        compact_long,       // 1.2 thousand, 1,2 tysiąca
        currency,           // $1,234.57
        accounting,         // ($1,234.57) for a negative amount where the locale writes it so
        currency_compact,   // $1.2K
    };

    enum class currency_display : uint8_t {
        symbol,           // $, US$, zł
        narrow_symbol,    // $
        code,             // USD
        name,             // 12,50 złotego: the currency's name in the number's plural form, from the display
                          // names of the locale (sgcl/txt/names/<locale>.h); the code where they are not included
    };

    enum class sign_display : uint8_t {
        automatic,     // -1, 0, 1
        always,        // -1, +0, +1
        never,         // 1, 0, 1
        except_zero,   // -1, 0, +1
        negative,      // -1, 0, 1, and no minus on a value that rounds to zero
    };

    // How a number is written; every field has the locale's default
    struct number_options {
        number_style style = number_style::decimal;
        int min_integer = 1;           // zeros in front up to this many integer digits
        int min_fraction = -1;         // -1: the style's (0; a currency's digits)
        int max_fraction = -1;         // -1: the style's (3; percent 0; a currency's digits)
        int min_significant = 0;       // with max_significant: significant digits instead of fraction digits
        int max_significant = 0;       // 0: fraction digits
        bool grouping = true;          // the locale's separators of thousands
        sign_display sign = sign_display::automatic;
        sgcl::rounding mode = sgcl::rounding::half_even;   // unnecessary: the digits as they are, none dropped
        txt::currency currency;        // none: the currency of the locale's region
        currency_display display = currency_display::symbol;
        bool cash = false;             // the currency's cash digits and rounding step
    };

    namespace detail::cldr {
        // A number as its decimal digits: d[0..n) the significant digits,
        // the most significant first, no zero at either end; the value is
        // 0.d * 10^point. Zero is n == 0.
        struct Decimal {
            static constexpr int Capacity = 200;
            char d[Capacity];
            int n = 0;
            int point = 0;
            bool negative = false;
            bool infinite = false;
            bool nan = false;
            bool sticky = false;   // digits past the capacity that were not zero

            SGCL_INLINE_HOT bool zero() const noexcept {
                return n == 0;
            }

            SGCL_API void trim() noexcept;
        };

        template<class T>
        inline Decimal decimal_of_integer(T v) noexcept {
            Decimal x;
            uint64_t a;
            if constexpr (std::is_signed_v<T>) {
                x.negative = v < 0;
                a = v < 0 ? uint64_t(0) - uint64_t(v) : uint64_t(v);
            } else {
                a = uint64_t(v);
            }
            char tmp[24];
            int k = 0;
            while (a) {
                tmp[k++] = char('0' + a % 10);
                a /= 10;
            }
            for (int i = 0; i < k; ++i) {
                x.d[i] = tmp[k - 1 - i];
            }
            x.n = k;
            x.point = k;
            x.trim();
            return x;
        }

        SGCL_API Decimal decimal_of_double(double v) noexcept;

        // The double of a decimal text, [-+]digits[.digits][e[-+]digits],
        // whatever the C locale's LC_NUMERIC (strtod reads "1.5" as 1 under
        // pl_PL): from_chars, and past the range of a double the infinity
        // or the zero the digits say ([charconv.from.chars] leaves the value
        // as it was there): 1E400 is inf, -1E400 -inf, 1E-400 0
        SGCL_API double double_of_text(std::string_view t) noexcept;

        // A decimal text: [-+]digits[.digits][e[-+]digits]; false when it
        // is not one
        SGCL_API bool decimal_of_text(std::string_view s, Decimal& x) noexcept;

        // Rounds to keep significant digits (keep <= 0: the rounding
        // position is above the leading digit) by mode; the unit of the
        // last kept digit is 10^(point - keep)
        SGCL_API void round_digits(Decimal& x, int keep, rounding mode) noexcept;

        // Rounds to a multiple of step units of 10^-fraction (cash: 5 for
        // 0.05): to the nearest by mode, in units of the step
        SGCL_API void round_increment(Decimal& x, int fraction, int step, rounding mode) noexcept;

        // Where a number is written: what fits, and a count of the whole
        struct Sink {
            char* at;
            char* end;
            size_t size = 0;

            SGCL_INLINE_HOT void put(char c) noexcept {
                if (at < end) {
                    *at++ = c;
                }
                ++size;
            }

            SGCL_INLINE_HOT void put(std::string_view s) noexcept {
                size_t room = size_t(end - at);
                size_t n = s.size() < room ? s.size() : room;
                for (size_t i = 0; i < n; ++i) {
                    at[i] = s[i];
                }
                at += n;
                size += s.size();
            }
        };

        SGCL_INLINE_HOT std::string_view number_text(uint32_t i) noexcept {
            return NumberTexts[i];
        }

        enum : int {
            SysDigits, SysDecimal, SysGroup, SysPercent, SysPlus, SysMinus, SysExponential, SysPerMille,
            SysInfinity, SysNaN, SysCurrencyDecimal, SysCurrencyGroup, SysApproximately,
            SysPatDecimal, SysPatPercent, SysPatScientific, SysPatCurrency, SysPatAccounting,
            SysCompactShort, SysCompactLong, SysCompactCurrency,
        };

        enum : int {
            PatPrefix, PatSuffix, PatNegPrefix, PatNegSuffix, PatMinInt, PatMaxInt, PatMinFrac, PatMaxFrac,
            PatGroup1, PatGroup2, PatExponent,
        };
    }

    namespace detail::cldr {
        struct NumberAccess;
    }

    // A locale's way of writing numbers and a choice of options, resolved
    // once: what to format many numbers with. A plain value: it holds
    // pointers into constant tables and lives anywhere.
    class number_format {
    public:
        number_format() noexcept
        : number_format(locale()) {
        }

        SGCL_API explicit number_format(const locale& l, const number_options& o = {}) noexcept;

        txt::locale where() const noexcept {
            return _locale;
        }

        const number_options& options() const noexcept {
            return _options;
        }

        template<class T>
        requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>)
        string format(T value) const {
            if constexpr (std::is_floating_point_v<T>) {
                return _format(double(value));   // the digits made in the library, not passed to it
            } else {
                detail::cldr::Decimal x = _decimal(value);
                return _string(x);
            }
        }

        // A number written as decimal text, "-1234.5678" or "1e30", as a
        // math::decimal or a database gives it: exact to 200 significant
        // digits; nullopt when the text is not one, or its point stands
        // more than a hundred thousand digits from its first digit
        SGCL_API optional<string> format(string_view decimal) const;

        // The text into memory the caller lends, nothing allocated: what
        // fits is written and the whole size comes back
        template<class T>
        requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>)
        size_t format_to(span<char> buffer, T value) const noexcept {
            detail::cldr::Decimal x = _decimal(value);
            detail::cldr::Sink out{buffer.data(), buffer.data() + buffer.size()};
            _write(x, out);
            return out.size;
        }

    private:
        template<class T>
        SGCL_INLINE_HOT static detail::cldr::Decimal _decimal(T value) noexcept {
            if constexpr (std::is_integral_v<T>) {
                return detail::cldr::decimal_of_integer(value);
            } else {
                return detail::cldr::decimal_of_double(double(value));
            }
        }

        SGCL_API string _string(detail::cldr::Decimal& x) const;

        // format(double): its digits and the text, one call
        SGCL_API string _format(double v) const;

        SGCL_INLINE_HOT bool _is_currency() const noexcept {
            return _options.style == number_style::currency || _options.style == number_style::accounting
                || _options.style == number_style::currency_compact;
        }

        SGCL_INLINE_HOT bool _is_compact() const noexcept {
            return _options.style == number_style::compact || _options.style == number_style::compact_long
                || _options.style == number_style::currency_compact;
        }

        // The fraction digits the options and the style give
        SGCL_INLINE_HOT void _fraction_digits(int& min_frac, int& max_frac) const noexcept;   // src/txt/number.cpp alone

        // Rounding by the options: significant digits, or fraction digits
        // with the currency's cash step; min_frac comes back for padding
        SGCL_API void _round(detail::cldr::Decimal& x, int& min_frac, int& min_sig) const noexcept;

        // The compact form: ICU's choice of the power of ten, the default
        // rounding (an integer, two significant digits at least), and the
        // magnitude chosen again when the rounding carried into the next
        // one (999,999 is 1M, not 1000K). Returns the form's text, empty
        // where the magnitude is not compacted.
        SGCL_API std::string_view _compact(detail::cldr::Decimal& x, int& min_frac, int& min_sig) const noexcept;

        // The fraction digits written: the number's own, padded to the
        // least fraction digits, and to the least significant ones (1.20
        // for three), which run from the leading digit (the zero of a
        // zero) to the last fraction digit
        SGCL_INLINE_HOT static int _fraction_shown(const detail::cldr::Decimal& x, int min_frac, int min_sig) noexcept;   // src/txt/number.cpp alone

        SGCL_API void _write_digits(detail::cldr::Sink& out, const detail::cldr::Decimal& x, int min_int, int min_frac,
                           int min_sig, bool grouping, std::string_view decimal, std::string_view group) const noexcept;

        SGCL_INLINE_HOT void _write_affix(detail::cldr::Sink& out, std::string_view affix, bool prefix) const noexcept;   // src/txt/number.cpp alone

        SGCL_API void _write(detail::cldr::Decimal& x, detail::cldr::Sink& out) const noexcept;

        // The amount and the currency's name in its plural form, by the
        // locale's unit pattern ("{0} {1}"): the number in the decimal
        // pattern with the currency's digits, its form from the digits shown
        SGCL_API void _write_named(detail::cldr::Decimal& x, detail::cldr::Sink& out) const noexcept;

        SGCL_API void _write_number(detail::cldr::Decimal& x, detail::cldr::Sink& out) const noexcept;

        txt::locale _locale;
        number_options _options;
        uint16_t _system[detail::cldr::NumberSystemsWidth] = {};
        uint16_t _pattern[detail::cldr::NumberPatternsWidth] = {};
        std::string_view _symbol;
        txt::currency _currency;
        uint16_t _index = 0;
        uint8_t _min_grouping = 1;
        uint8_t _currency_digits = 2;
        uint8_t _increment = 0;
        uint8_t _symbol_spacing = 3;

        friend struct detail::cldr::NumberAccess;
    };

    namespace detail::cldr {
        // What message_format needs of a format beyond its public face: a
        // number already in decimal digits appended to a buffer, and the
        // locale's symbols for the affixes of a pattern of its own
        struct NumberAccess {
            SGCL_API static void append(const number_format& f, const Decimal& x, std::string& out);

            // SysMinus, SysPlus, SysPercent, SysPerMille
            SGCL_INLINE_HOT static std::string_view symbol(const number_format& f, int which) noexcept {
                return number_text(f._system[which]);
            }

            // what the reader of numbers (number_parse.h) needs: a value of
            // the pattern (PatPrefix... as texts, PatGroup1... as numbers),
            // the currency and the locale's index
            SGCL_INLINE_HOT static uint16_t pattern(const number_format& f, int which) noexcept {
                return f._pattern[which];
            }

            SGCL_INLINE_HOT static const txt::currency& currency(const number_format& f) noexcept {
                return f._currency;
            }

            SGCL_INLINE_HOT static uint16_t index(const number_format& f) noexcept {
                return f._index;
            }

            // the symbol of a currency format (its code where the symbol is
            // the code), the no-break space CLDR's currencySpacing puts
            // between it and a digit it faces with a letter
            SGCL_API static void currency_symbol(const number_format& f, std::string& out, bool facing_after,
                                        bool facing_before);

            SGCL_INLINE_HOT static int currency_digits(const number_format& f) noexcept {
                return f._currency_digits;
            }

            // the group sizes of a pattern of its own (#,##,##0: 3 then 2),
            // grouping from the first separator a pattern places
            SGCL_INLINE_HOT static void set_grouping(number_format& f, int first, int rest) noexcept {
                f._pattern[PatGroup1] = uint16_t(first);
                f._pattern[PatGroup2] = uint16_t(rest);
                f._min_grouping = 1;
            }
        };
    }

    // A number in a locale, the one-line form: format_number(1234.5,
    // txt::locale("pl")) is "1234,5"
    template<class T>
    requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>)
    string format_number(T value, const locale& l = {}, const number_options& o = {}) {
        return number_format(l, o).format(value);
    }

    // An amount of a currency: format_currency(12.5, txt::currency("PLN"),
    // txt::locale("pl")) is "12,50 zł"
    template<class T>
    requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>)
    string format_currency(T amount, const currency& c, const locale& l = {},
                           currency_display d = currency_display::symbol) {
        number_options o;
        o.style = number_style::currency;
        o.currency = c;
        o.display = d;
        return number_format(l, o).format(amount);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::number_options) == 32);
    static_assert(alignof(sgcl::txt::number_options) == 4);
    static_assert(sizeof(sgcl::txt::number_format) == 128);
    static_assert(alignof(sgcl::txt::number_format) == 8);
}
#endif
// ABI layout end
