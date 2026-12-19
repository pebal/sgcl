//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/spell/detail/registry.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Numbers spelled out in words, CLDR's rule-based number formats (LDML Part 3,
// section 6, the rules of ICU's RuleBasedNumberFormat): "sto dwadzieścia
// trzy", "one hundred twenty-three", "123rd", "dreiundzwanzigste", and an
// amount in words as an invoice writes it, "sto dwadzieścia trzy złote polskie 45/100".
// Written from the specification of the rules: a rule set is a list of rules
// for the numbers from each rule's base value up, a rule's text has literal
// words and substitutions — the quotient by the rule's divisor (←←), the
// remainder (→→), the number itself in another rule set (=%name=) or a
// decimal pattern (=#,##0=), a part dropped where the remainder is zero
// ([...]) and the plural form of the quotient ($(cardinal,one{...}other{...})$).
//
// The rules of a language are an optional header, sgcl/txt/spell/<locale>.h,
// as the display names are (DESIGN 493, 494): a program includes the
// languages it spells numbers in, and a locale whose header is not included
// has its numbers written in digits.
namespace sgcl::inline v1::txt {
    // Which words: a cardinal ("dwadzieścia trzy"), an ordinal ("twenty-third",
    // "dwudziesty trzeci" where the language has the rules), the numbering of
    // a count, a year ("nineteen eighty-four"), or digits with an ordinal's
    // ending ("23rd", "23.")
    enum class spell_style : uint8_t {
        cardinal,
        ordinal,
        numbering,
        year,
        digits_ordinal,
    };

    // A style, or a rule set of the language by its name, which a style does
    // not reach: the genders and cases of a language ("spellout-cardinal-
    // feminine", "spellout-ordinal-masculine-genitive"); spell_rule_sets lists
    // a locale's
    struct spell_options {
        spell_style style = spell_style::cardinal;
        string rule_set;
    };

    namespace detail {
        class StringOut;   // src/txt/detail/string_out.h: the text straight into its string (DESIGN 1028)
    }

    namespace detail::spell {
        // A rule: its base value and divisor (radix ^ exponent), its text
        struct Rule {
            int64_t base = 0;
            int64_t divisor = 1;
            std::string_view text;
        };

        struct RuleSet {
            std::string_view name;   // with its % or %%
            std::vector<Rule> rules;
            const Rule* negative = nullptr;
            const Rule* improper = nullptr;    // x.x
            const Rule* proper = nullptr;      // 0.x
            const Rule* infinity = nullptr;
            const Rule* nan = nullptr;
            Rule negative_rule, improper_rule, proper_rule, infinity_rule, nan_rule;
        };

        // A file's rule sets read once a thread: its own and its parents',
        // its own first. They depend on the file alone (the speller gets the
        // locale apart), so every locale the file serves shares them
        struct Rules {
            std::vector<std::unique_ptr<RuleSet>> sets;
            const Table* table = nullptr;   // the file they were read from

            SGCL_API const RuleSet* find(std::string_view name) const noexcept;
        };

        SGCL_API int64_t power(int64_t radix, int exponent) noexcept;

        SGCL_API void read_set(Rules& out, std::string_view text);

        // The file of a locale's rules or of its nearest parent that has
        // one, or none where no such header is included
        SGCL_API const Table* table_for(const locale& l);

        // The rule sets read on this thread, one entry a file: as many as
        // the headers included, however many locales they serve (en-AA ...
        // en-ZZ, en-001 ... en-999 share en's). Entries are never removed:
        // rules_of remembers pointers to them
        SGCL_API std::vector<std::unique_ptr<Rules>>& rules_store() noexcept;

        // The same, to look at (a test counts its entries)
        SGCL_API const std::vector<std::unique_ptr<Rules>>& rules_cache() noexcept;

        // The rules of a locale, read once a thread, or none where its
        // header is not included. The last eight locales asked for are
        // remembered by their packed key, so a program spelling in one or a
        // few locales finds them without walking the parents
        SGCL_API const Rules* rules_of(const locale& l);

        // The writer of numbers by rules
        class Speller {
        public:
            SGCL_API Speller(const Rules& r, const locale& l) noexcept;

            SGCL_API void integer(const RuleSet& set, int64_t n, StringOut& out, int depth = 0);

            SGCL_API void real(const RuleSet& set, double x, StringOut& out, int depth = 0);

        private:
            // The rule of the last base value not above n, or the one before it
            // where n is a multiple of the rule's divisor that its base is not
            // and the rule has a remainder to write (the rollback of the rules)
            SGCL_API const Rule* normal(const RuleSet& set, int64_t n) const noexcept;

            // a rule whose only substitution is =...=: it hands the number to
            // another rule set or a pattern unchanged
            SGCL_API static bool passes_on(const Rule& r) noexcept;

            // A part of a rule's text: a substitution's kind and its content
            struct Token {
                char kind;              // 'L' ←, 'R' →, '3' →→→, 'E' =
                std::string_view what;  // empty, a rule set's name, a decimal pattern
            };

            static bool starts(std::string_view s, size_t i, std::string_view w) noexcept {
                return s.substr(i, w.size()) == w;
            }

            SGCL_API void apply(const RuleSet& set, const Rule& rule, int64_t n, StringOut& out, int depth, double fraction,
                       bool fractional, bool negative_real = false, std::string_view digits = {});

            // $(cardinal,one{tysiące}few{...}other{tysięcy})$ of the quotient
            SGCL_API void plural_part(std::string_view body, int64_t q, StringOut& out) const;

            // a decimal pattern: #,##0 (grouped), 0, #,##0.# (fraction digits)
            SGCL_API void pattern(std::string_view p, double v, bool integral, StringOut& out) const;

            // the digits after the point of a positive finite number, as its
            // shortest text has them: 123.45 gives 45, 1e-70 sixty-nine zeros
            // and a one. Read from the scientific form, which fits 32 bytes
            // for every double (the fixed form of 1e-70 does not fit 64)
            SGCL_API static std::string fraction_digits(double x);

            // the fraction as a double read back from its digits: 0.45, not
            // 0.45000000000000284, for a pattern or a rule set of fractions
            SGCL_API static double fraction_value(std::string_view digits, double fallback);

            SGCL_API void substitute(const RuleSet& set, const Rule& rule, Token tok, int64_t n, int64_t q, int64_t r, double fraction,
                            bool fractional, StringOut& out, int depth, bool negative_real = false,
                            std::string_view digits = {});

            // a fraction by a rule set of denominators: the rule whose base gives
            // the nearest fraction, its numerator for the quotient
            SGCL_API void fraction_set(const RuleSet& set, double f, StringOut& out, int depth);

            const Rules& _r;
            locale _l;
            double _negative = 0;   // the number without its sign, in a negative rule of a fraction
            // the net of the stack left (DESIGN 1625): the lowest frame
            // address at which a level may go deeper, read at the first
            // look of a speller (0 until then; 1: never cut)
            uintptr_t _floor = 0;
        };

        // The public rule set of a style: its name or the first whose name
        // starts with it (spellout-cardinal-masculine for spellout-cardinal)
        SGCL_API const RuleSet* set_of(const Rules& r, const spell_options& o) noexcept;
    }

    namespace detail::spell {
        SGCL_API string spell_integer(int64_t n, const locale& l, const spell_options& o);

        SGCL_API string spell_real(double x, const locale& l, const spell_options& o);
    }

    // A number in words: spell_out(123, txt::locale("pl")) is "sto
    // dwadzieścia trzy", ordinal in English "one hundred twenty-third"; a
    // number with a fraction as the language's rules say it, "jeden
    // przecinek pięć"; the number in digits where the locale's header
    // (sgcl/txt/spell/<locale>.h) is not included or its language has no
    // rules of the style. Any arithmetic type but bool: an integer above
    // 2^63 - 1 is spelled as a double
    template<class T>
    requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>)
    string spell_out(T n, const locale& l = {}, const spell_options& o = {}) {
        if constexpr (std::is_integral_v<T>) {
            if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(int64_t)) {
                if (n > T(INT64_MAX)) {
                    return detail::spell::spell_real(double(n), l, o);
                }
            }
            return detail::spell::spell_integer(int64_t(n), l, o);
        } else {
            return detail::spell::spell_real(double(n), l, o);
        }
    }

    // The names of a locale's public rule sets, to choose a gender or a case
    // by (spell_options::rule_set): "spellout-cardinal-feminine"...; none
    // where its header is not included
    SGCL_API vector<string> spell_rule_sets(const locale& l = {});

    // An amount in words as an invoice or a cheque writes it: the whole units
    // spelled out, the currency's name in the plural form of that number, the
    // minor units in digits over their count — spell_amount(123.45,
    // txt::currency("PLN"), txt::locale("pl")) is "sto dwadzieścia trzy złote
    // 45/100". The name comes from the display names (sgcl/txt/names/<locale>.h;
    // the code where it is not included), the words from the rules
    // (sgcl/txt/spell/<locale>.h); the options choose the rule set, a gender
    // (the masculine of a language that has genders by default)
    SGCL_API string spell_amount(double amount, const currency& c, const locale& l = {}, const spell_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::spell_options) == 16);
    static_assert(alignof(sgcl::txt::spell_options) == 8);
}
#endif
// ABI layout end
