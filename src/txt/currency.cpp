//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/currency.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/names/detail/lookup.h>
#include <sgcl/txt/names/detail/registry.h>
#include <src/txt/detail/cldr_currencies.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace sgcl::inline v1::txt {
    currency currency::of(const locale& l) noexcept {
        using A = detail::cldr::LocaleAccess;
        uint64_t key = A::key(l);
        if (!A::region(key)) {
            key = detail::cldr::maximize(key);
        }
        size_t i = detail::cldr::find(detail::cldr::RegionCurrencyKeys, uint16_t(A::region(key)));
        if (i == std::size(detail::cldr::RegionCurrencyKeys)) {
            return currency();
        }
        currency c;
        c._code = detail::cldr::CurrencyCodes[detail::cldr::RegionCurrencies[i]];
        return c;
    }

    expected<currency, code_error> currency::_parse(std::string_view s) noexcept {
        for (size_t i = 0; i < s.size() && i < 3; ++i) {
            char c = s[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
                return unexpected(code_error(code_error::kind::currency, i));
            }
        }
        if (s.size() != 3) {
            return unexpected(code_error(code_error::kind::currency, s.size() < 3 ? s.size() : 3));
        }
        currency c;
        c._code = _pack(s);
        return c;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        uint32_t symbol_entry(uint32_t run, uint16_t code_index) noexcept {
            size_t first = run >> 16;
            size_t n = run & 0xFFFF;
            size_t lo = 0;
            while (n > 0) {
                size_t half = n / 2;
                if ((CurrencySymbols[first + lo + half] & 0x1FF) < code_index) {
                    lo += half + 1;
                    n -= half + 1;
                } else {
                    n = half;
                }
            }
            if (lo >= (run & 0xFFFF)) {
                return UINT32_MAX;
            }
            uint32_t e = CurrencySymbols[first + lo];
            return (e & 0x1FF) == code_index ? e : UINT32_MAX;
        }

        uint32_t locale_symbol(const uint32_t* runs, uint16_t locale_index, uint16_t code_index) noexcept {
            uint32_t e = symbol_entry(runs[locale_index], code_index);
            if (e == UINT32_MAX && CurrencyBase[locale_index]) {
                e = symbol_entry(runs[CurrencyBase[locale_index]], code_index);
            }
            return e;
        }

        CurrencyText currency_text(const currency& c, uint16_t locale_index, bool narrow) noexcept {
            uint16_t code = CurrencyAccess::packed(c);
            size_t ci = find(CurrencyCodes, code);
            if (ci != std::size(CurrencyCodes)) {
                if (narrow) {
                    uint32_t e = locale_symbol(CurrencyNarrowRuns, locale_index, uint16_t(ci));
                    if (e != UINT32_MAX && (e >> 16)) {
                        return {CurrencyTexts[e >> 16], uint8_t((e >> 9) & 3)};
                    }
                    if (CurrencyNarrow[ci]) {
                        return {CurrencyTexts[CurrencyNarrow[ci] & 0xFFFF],
                                uint8_t(CurrencyNarrow[ci] >> 16)};
                    }
                }
                uint32_t e = locale_symbol(CurrencySymbolRuns, locale_index, uint16_t(ci));
                if (e != UINT32_MAX && (e >> 16)) {
                    return {CurrencyTexts[e >> 16], uint8_t((e >> 9) & 3)};
                }
            }
            return {std::string_view(), 3};   // the code itself, letters on both sides
        }

        string currency_symbol(const currency& c, uint16_t locale_index, bool narrow) {
            CurrencyText t = currency_text(c, locale_index, narrow);
            if (!t.text.empty()) {
                return string(t.text);
            }
            return c.code();
        }
    }
}

namespace sgcl::inline v1::txt {
    auto currency::code() const -> string {
        char out[3];
        return string(std::string_view(out, _text(out)));
    }

    size_t currency::_text(char* out) const noexcept {
        if (!_code) {
            return 0;
        }
        for (int i = 0; i < 3; ++i) {
            out[i] = char('A' - 1 + ((_code >> (5 * (2 - i))) & 31));
        }
        return 3;
    }

    uint16_t currency::_info() const noexcept {
        size_t i = detail::cldr::find(detail::cldr::CurrencyCodes, _code);
        return i == std::size(detail::cldr::CurrencyCodes) ? 2 | (2 << 4) : detail::cldr::CurrencyInfo[i];
    }

    namespace detail::cldr {
        string currency_name(const currency& c, const locale& in, uint32_t form) {
            auto chain = names::chain_of(in);
            uint16_t code = CurrencyAccess::packed(c);
            for (uint32_t f : {form, form ? 6u : 0u, 0u}) {
                std::string_view v = names::first_of(chain, [&](const names::Table& t) {
                    return names::currency_name(t, code, f);
                });
                if (!v.empty()) {
                    return string(v);
                }
            }
            return c.code();
        }
    }
}
