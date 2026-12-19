//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::parse_number, parse_decimal, parse_percent and parse_currency: every
// number number_format writes in every locale of CLDR read back to the value
// (decimal, percent, scientific and currency styles), the leniency on the
// kinds of space, and the strictness elsewhere by hand.
#include <sgcl/txt.h>
#include <tests/types.h>

#include <cmath>
#include <limits>
#include <random>
#include <string>

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // every locale the data has
    std::vector<std::string> all_locales() {
        std::vector<std::string> out;
        for (const auto* k : {"af", "am", "ar", "as", "az", "be", "bg", "bn", "bs", "ca", "cs", "cy", "da", "de", "de-CH",
                              "el", "en", "en-IN", "es", "es-MX", "et", "eu", "fa", "fi", "fil", "fr", "fr-CH", "ga", "gl",
                              "gu", "he", "hi", "hr", "hu", "hy", "id", "is", "it", "ja", "ka", "kk", "km", "kn", "ko", "ky",
                              "lo", "lt", "lv", "mk", "ml", "mn", "mr", "ms", "my", "nb", "ne", "nl", "or", "pa", "pl", "ps",
                              "pt", "pt-PT", "ro", "ru", "si", "sk", "sl", "sq", "sr", "sr-Latn", "sv", "sw", "ta", "te",
                              "th", "tr", "uk", "ur", "uz", "vi", "zh", "zh-Hant", "zu", "ar-EG", "fa-AF", "ne-IN", "bn-IN"}) {
            out.push_back(k);
        }
        return out;
    }
}

TEST(NumberParse_Tests, RoundTripEveryLocale) {
    std::mt19937_64 rng(9);
    size_t checked = 0;
    for (const auto& tag : all_locales()) {
        txt::locale l{string(tag)};
        for (int i = 0; i < 300; ++i) {
            double v = double(int64_t(rng() % 2000000000) - 1000000000) / std::pow(10.0, double(rng() % 4));
            for (auto style : {txt::number_style::decimal, txt::number_style::percent, txt::number_style::scientific}) {
                txt::number_options o;
                o.style = style;
                o.max_fraction = 6;
                string written = txt::number_format(l, o).format(v);
                auto back = txt::parse_number(written, l, o);
                ASSERT_TRUE(back) << tag << " " << text(written) << ": " << text(back.error().message());
                double want = std::stod(text(txt::number_format(txt::locale(), {.style = txt::number_style::decimal,
                                                                                .max_fraction = 9, .grouping = false})
                                                 .format(style == txt::number_style::percent ? v : v)));
                if (style == txt::number_style::scientific) {
                    ASSERT_NEAR(*back, v, std::fabs(v) * 1e-3 + 1e-9) << tag << " " << text(written);
                } else {
                    ASSERT_NEAR(*back, want, std::fabs(want) * 1e-12 + 1e-9) << tag << " " << text(written);
                }
                ++checked;
            }
            // an amount, in the locale's currency and in euros
            for (const char* code : {"", "EUR", "JPY"}) {
                txt::number_options o;
                o.style = txt::number_style::currency;
                if (*code) {
                    o.currency = txt::currency(string(code));
                }
                double amount = std::round(v * 100) / 100;
                string written = txt::number_format(l, o).format(amount);
                auto back = txt::parse_currency(written, l, o);
                ASSERT_TRUE(back) << tag << " " << text(written) << ": " << text(back.error().message());
                txt::currency want = *code ? txt::currency(string(code)) : txt::currency::of(l);
                if (want) {
                    EXPECT_EQ(back->currency, want) << tag << " " << text(written);
                }
                ++checked;
            }
        }
    }
    EXPECT_GT(checked, 100000u);
}

TEST(NumberParse_Tests, Polish) {
    txt::locale pl("pl");
    EXPECT_EQ(*txt::parse_number("1234,56", pl), 1234.56);
    EXPECT_EQ(*txt::parse_number("1 234,56", pl), 1234.56);
    EXPECT_EQ(*txt::parse_number("1 234,56", pl), 1234.56);
    EXPECT_EQ(*txt::parse_number("1 234,56", pl), 1234.56);
    EXPECT_EQ(*txt::parse_number("  -7  ", pl), -7);
    EXPECT_EQ(*txt::parse_number("−7", pl), -7);
    EXPECT_EQ(*txt::parse_number("+7", pl), 7);
    EXPECT_EQ(*txt::parse_number(",5", pl), 0.5);
    EXPECT_EQ(*txt::parse_number("12 345 678", pl), 12345678);
    EXPECT_EQ(text(*txt::parse_decimal("12 345 678 901 234 567,89", pl)), "12345678901234567.89");
    EXPECT_EQ(text(*txt::parse_decimal("-0,0500", pl)), "-0.05");
    EXPECT_EQ(text(*txt::parse_decimal("-0", pl)), "0");
    EXPECT_EQ(text(*txt::parse_decimal("000123", pl)), "123");
    EXPECT_EQ(*txt::parse_percent("12,5 %", pl), 0.125);
    EXPECT_EQ(*txt::parse_percent("12,5%", pl), 0.125);
    EXPECT_FALSE(txt::parse_percent("12,5", pl));
    auto a = txt::parse_currency("1 234,56 zł", pl);
    ASSERT_TRUE(a);
    EXPECT_EQ(text(a->number), "1234.56");
    EXPECT_EQ(a->currency, txt::currency(string("PLN")));
    auto b = txt::parse_currency("12,50 PLN", pl);
    ASSERT_TRUE(b);
    EXPECT_EQ(text(b->number), "12.5");
    auto c = txt::parse_currency("-3,99 €", pl);
    ASSERT_TRUE(c);
    EXPECT_EQ(text(c->number), "-3.99");
    EXPECT_EQ(c->currency, txt::currency(string("EUR")));
    auto d = txt::parse_currency("12,50zł", pl);
    ASSERT_TRUE(d);
    EXPECT_EQ(text(d->number), "12.5");
}

TEST(NumberParse_Tests, Strict) {
    txt::locale pl("pl"), de("de"), en("en"), hi("en-IN");
    struct Bad {
        const char* text;
        const char* locale;
        const char* why;
    };
    const Bad bad[] = {
        {"", "pl", "a number expected"},
        {"   ", "pl", "a number expected"},
        {"1,234.56", "pl", "a character that is no part of a number here"},
        {"1 23 456", "pl", "a separator of groups where the locale's groups do not put one"},
        {"12 34", "pl", "a separator of groups where the locale's groups do not put one"},
        {"1.234", "pl", "a character that is no part of a number here"},
        {"1.23", "de", "a separator of groups where the locale's groups do not put one"},
        {"1,23", "en", "a separator of groups where the locale's groups do not put one"},
        {"12abc", "en", "a character that is no part of a number here"},
        {"--5", "en", "digits expected"},
        {"1e5", "en", "a character that is no part of a number here"},
        {",", "pl", "digits expected"},
        {"12,50", "pl", nullptr},   // fine as a number, refused below as an amount
    };
    for (const auto& b : bad) {
        auto n = txt::parse_number(b.text, txt::locale(b.locale));
        if (!b.why) {
            EXPECT_TRUE(n) << b.text;
            continue;
        }
        ASSERT_FALSE(n) << b.text << " in " << b.locale;
        EXPECT_NE(text(n.error().message()).find(b.why), std::string::npos) << b.text << ": " << text(n.error().message());
        EXPECT_LE(n.error().offset(), std::string(b.text).size());
    }
    EXPECT_FALSE(txt::parse_currency("12,50", pl));
    EXPECT_NE(text(txt::parse_currency("12,50", pl).error().message()).find("currency's symbol"), std::string::npos);
    EXPECT_NE(text(txt::parse_currency("-12,50", pl).error().message()).find("currency's symbol"), std::string::npos);
    EXPECT_EQ(*txt::parse_number("1.234,5", de), 1234.5);
    EXPECT_EQ(*txt::parse_number("12,34,567", hi), 1234567);   // the groups of India
    EXPECT_FALSE(txt::parse_number("1,234,567", hi));
    EXPECT_EQ(*txt::parse_number("1,234,567", en), 1234567);
    // native digits, and ASCII ones in the same locale
    txt::locale ar("ar-EG");
    EXPECT_EQ(*txt::parse_number("١٢٣", ar), 123);
    EXPECT_EQ(*txt::parse_number("123", ar), 123);
    // the scientific style's exponent
    EXPECT_EQ(*txt::parse_number("1,5E3", pl, {.style = txt::number_style::scientific}), 1500);
    EXPECT_EQ(*txt::parse_number("1,5E-3", pl, {.style = txt::number_style::scientific}), 0.0015);
    EXPECT_FALSE(txt::parse_number("1,5E", pl, {.style = txt::number_style::scientific}));
    EXPECT_FALSE(txt::parse_number("1,5E999999", pl, {.style = txt::number_style::scientific}));
    // infinity and not-a-number of the locale
    EXPECT_TRUE(std::isinf(*txt::parse_number("∞", en)));
    EXPECT_TRUE(std::isnan(*txt::parse_number("NaN", en)));
    // the Swiss apostrophes stand for one another
    txt::locale ch("de-CH");
    EXPECT_EQ(*txt::parse_number("1’234.5", ch), 1234.5);
    EXPECT_EQ(*txt::parse_number("1'234.5", ch), 1234.5);
    // a number past a double's range
    EXPECT_TRUE(std::isinf(*txt::parse_number(string("1" + std::string(400, '0')), en)));
    EXPECT_EQ(text(*txt::parse_decimal(string("1" + std::string(400, '0')), en)), "1" + std::string(400, '0'));
    // an accounting negative
    auto acc = txt::parse_currency("($3.50)", en, {.style = txt::number_style::accounting, .currency = txt::currency(string("USD"))});
    ASSERT_TRUE(acc) << text(acc.error().message());
    EXPECT_EQ(text(acc->number), "-3.5");
}

// A number past the range of a double: the infinity or the zero its digits
// say, signed; [charconv.from.chars] leaves the value as it was there, so the
// result was 0 whatever the digits (1E400 and -1E400 were 0)
TEST(NumberParse_Tests, OutOfRange) {
    txt::locale en("en");
    txt::number_options sci{.style = txt::number_style::scientific};
    EXPECT_EQ(*txt::parse_number("1E400", en, sci), std::numeric_limits<double>::infinity());
    EXPECT_EQ(*txt::parse_number("-1E400", en, sci), -std::numeric_limits<double>::infinity());
    double tiny = *txt::parse_number("1E-400", en, sci);
    EXPECT_EQ(tiny, 0.0);
    EXPECT_FALSE(std::signbit(tiny));
    double negative_tiny = *txt::parse_number("-1E-400", en, sci);
    EXPECT_EQ(negative_tiny, 0.0);
    EXPECT_TRUE(std::signbit(negative_tiny));
    // 400 digits in the decimal style, and the edges of the range
    EXPECT_EQ(*txt::parse_number(string(("1" + std::string(400, '0')).c_str()), en),
              std::numeric_limits<double>::infinity());
    EXPECT_EQ(*txt::parse_number("1.7976931348623157E308", en, sci), std::numeric_limits<double>::max());
    EXPECT_EQ(*txt::parse_number("1E308", en, sci), 1e308);
    EXPECT_EQ(*txt::parse_number("1E309", en, sci), std::numeric_limits<double>::infinity());
    // the exact text is unaffected
    EXPECT_EQ(text(*txt::parse_decimal("1E400", en, sci)), "1" + std::string(400, '0'));
}

// The double of a decimal text, which parse_number and message_format read
// with: never by the C locale's LC_NUMERIC, and past the range the infinity
// or zero its leading digit's place says
TEST(NumberParse_Tests, DoubleOfText) {
    using txt::detail::cldr::double_of_text;
    EXPECT_EQ(double_of_text("1.5"), 1.5);
    EXPECT_EQ(double_of_text("+1.5"), 1.5);
    EXPECT_EQ(double_of_text("-1.5"), -1.5);
    EXPECT_EQ(double_of_text("2.5e2"), 250);
    EXPECT_EQ(double_of_text("0.0001E400"), std::numeric_limits<double>::infinity());   // 1E396
    EXPECT_EQ(double_of_text("1000E-400"), 0.0);                                         // 1E-397
    EXPECT_EQ(double_of_text("-" + std::string(400, '9')), -std::numeric_limits<double>::infinity());
    EXPECT_EQ(double_of_text("0." + std::string(400, '0') + "1"), 0.0);
    EXPECT_EQ(double_of_text("1e+400"), std::numeric_limits<double>::infinity());
}
