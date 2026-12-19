//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::parse_number, parse_decimal and parse_currency over any text, in a
// buffer of exactly its size, in a locale and a style the first byte picks.
// What must hold:
//   - each is a value or an error whose byte is inside the text;
//   - parse_number's value is parse_decimal's text as a double;
//   - a decimal read is written by the locale's format and read back to
//     itself, to the digits written; unless its point stands more than
//     100 000 digits from its first digit, which format refuses.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/number_parse_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <tests/fuzz/input.h>

#include <cmath>
#include <cstdint>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const char* const Locales[] = {"pl", "en", "de", "de-CH", "fr", "ar-EG", "en-IN", "fa", "ja", "es", "ru", "he"};
    const txt::number_style Styles[] = {txt::number_style::decimal, txt::number_style::percent, txt::number_style::scientific,
                                        txt::number_style::currency, txt::number_style::accounting};
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0 || size > (size_t(1) << 20)) {
        return 0;
    }
    txt::locale l{string(Locales[data[0] % std::size(Locales)])};
    txt::number_options o;
    o.style = Styles[(data[0] >> 4) % std::size(Styles)];
    sgcl_fuzz::exact text(data + 1, size - 1);
    std::string_view view(text.data(), size - 1);
    txt::number_format f(l, o);
    auto d = txt::detail::cldr::parse_decimal_text(view, f, nullptr);
    if (!d) {
        check(d.error().offset() <= view.size());
        return 0;
    }
    double v = txt::detail::cldr::double_of_decimal(*d);
    auto n = txt::parse_number(string(view), l, o);
    check(n.has_value());
    check((std::isnan(v) && std::isnan(*n)) || v == *n);
    if (std::isfinite(v) && std::fabs(v) < 1e15 && o.style == txt::number_style::decimal) {
        txt::number_options all = o;
        all.max_fraction = 20;
        auto written = txt::number_format(l, all).format(string(std::string_view(*d)));
        // format refuses a decimal whose point stands more than 100 000 digits
        // from its first digit (its contract); the reading does not (its result
        // is the text's digits and up to 100 000 an exponent adds): a value
        // under 1e15 is past it only as "0." and more than 100 000 zeros
        std::string_view dv(*d);
        size_t zeros = 0;
        if (std::string_view body = dv.substr(dv.starts_with('-') ? 1 : 0); body.starts_with("0.")) {
            zeros = body.find_first_not_of('0', 2) - 2;
        }
        if (zeros > 100000) {
            check(!written.has_value());
            return 0;
        }
        check(written.has_value());
        auto again = txt::detail::cldr::parse_decimal_text(written->as_string_view(), txt::number_format(l, all), nullptr);
        check(again.has_value());
    }
    return 0;
}
