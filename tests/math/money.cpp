//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math::money (sgcl/math/money.h): the forms of the text and their
// refusals, arithmetic within one currency, the currencies' digits (CLDR:
// JPY 0, BHD 3; CHF's cash step 0.05, HUF's cash digits 0), allocate's
// examples worked by hand and its property on random cases (the parts sum to
// the amount, each within one minor unit of its exact share — the share
// computed apart as a fraction), format() against ICU 78 (tools/
// cldr_oracle.cpp's "num <locale> currency/<code> <amount>", its answers
// written below), the text door through JSON, and the memory of allocate
// per part.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/encoding/json.h>
#include <sgcl/math/math.h>
#include <sgcl/math/money.h>

#include <random>
#include <set>
#include <string>
#include <utility>

using math::decimal;
using math::money;

namespace {
    decimal D(const char* s) {
        return decimal(string(s));
    }

    txt::currency C(const char* code) {
        return txt::currency(string(code));
    }

    std::string text(const money& m) {
        return std::string(m.to_string().as_string_view());
    }

    std::vector<std::string> texts(const vector<money>& v) {
        std::vector<std::string> out;
        for (const auto& m : v) {
            out.push_back(text(m));
        }
        return out;
    }

    struct priced {
        string name;
        money price;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("price", price);
        }
    };
}

TEST(Money, TheTextForms) {
    EXPECT_EQ(text(money("12.50 PLN")), "12.50 PLN");
    EXPECT_EQ(text(money("PLN 12.50")), "12.50 PLN");
    EXPECT_EQ(text(money("12.5 pln")), "12.50 PLN");     // a code in any case; the amount at least at the digits
    EXPECT_EQ(text(money("-0.005 USD")), "-0.005 USD");  // more digits than the currency's: kept
    EXPECT_EQ(text(money("1250 JPY")), "1250 JPY");
    EXPECT_EQ(text(money("1.5 BHD")), "1.500 BHD");
    EXPECT_EQ(text(money()), "0");
    EXPECT_EQ(money("12.50 PLN").amount().scale(), 2);
    EXPECT_EQ(money("12.50 PLN").currency(), C("PLN"));
    // the refusals, each at its byte
    auto at = [](const char* s) {
        auto m = money::parse(string(s));
        EXPECT_FALSE(m.has_value()) << s;
        return m ? size_t(-1) : m.error().offset();
    };
    EXPECT_EQ(at(""), 0u);
    EXPECT_EQ(at("12.50"), 5u);          // no code
    EXPECT_EQ(at("12.50 PL"), 6u);
    EXPECT_EQ(at("12.50 PLNX"), 6u);
    EXPECT_EQ(at("12.50  PLN"), 6u);     // two spaces
    EXPECT_EQ(at("12,50 PLN"), 2u);
    EXPECT_EQ(at("1e3 PLN"), 1u);        // no exponent
    EXPECT_EQ(at("+1 PLN"), 0u);
    EXPECT_EQ(at("12. PLN"), 3u);
    EXPECT_EQ(at(".5 PLN"), 0u);
    EXPECT_EQ(at("- PLN"), 1u);
    EXPECT_EQ(at("NaN PLN"), 4u);       // read as the code NAN and the amount PLN
    EXPECT_EQ(at("PLN12.50"), 3u);
    EXPECT_EQ(at("PL 12.50"), 0u);
    EXPECT_EQ(at("12.50 P1N"), 6u);
    EXPECT_EQ(at(" 12.50 PLN"), 0u);
    EXPECT_EQ(at("12.50 PLN "), 6u);
    EXPECT_EQ(at(std::string(1025, '1').c_str()), 1024u);   // longer than 1024 bytes: refused before reading
    EXPECT_TRUE(money::parse(string(std::string(1020, '1') + " JPY")).has_value());   // 1024 bytes, and as written
    EXPECT_THROW(money(string("12.50")), bad_expected_access<math::parse_error>);
    EXPECT_NE(std::string(money::parse(string("12.50 P1N")).error().message().as_string_view()).find("currency"), std::string::npos);
    // the constructors' contract
    EXPECT_THROW(money(D("1"), txt::currency()), std::invalid_argument);
    EXPECT_THROW(money(decimal(std::nan("")), C("PLN")), std::invalid_argument);
    EXPECT_EQ(text(money(1250, C("PLN"), std::in_place)), "12.50 PLN");
    EXPECT_EQ(text(money(1250, C("JPY"), std::in_place)), "1250 JPY");
    EXPECT_EQ(text(money(-1, C("BHD"), std::in_place)), "-0.001 BHD");
}

// parse reads back what to_string writes (the stage close's fuzz input,
// tests/math/fuzz/seeds/money/round-trip-1024: 1020 digits and " PlN", read,
// written as 1027 bytes, "….00 PLN", and that refused as too long). The
// writer adds the currency's digits to an amount that has fewer (a point and
// up to four zeros), so a text of at most 1024 bytes whose value to_string
// writes in more is refused too, at the amount's end. Texts of 1012 to 1025
// bytes in both forms, at currencies of 0, 2, 3 and 4 digits, of amounts
// whole, with a shorter and a full fraction, negative, with zeros in front
// and a negative zero; the expected length of the written text is the
// amount at max(its scale, the digits) as decimal writes it, a space and
// the code (to_string's page).
TEST(Money, ParseReadsWhatToStringWrites) {
    auto written = [](const std::string& amount, const txt::currency& c) {
        decimal a = D(amount.c_str());
        const int32_t d = int32_t(c.digits());
        const decimal shown = a.scale() < d ? a.rescale(d) : a;
        return shown.to_string().size() + 4;
    };
    auto too_long_written = [](const math::parse_error& e) {
        return std::string(e.message().as_string_view()).find("as to_string writes it") != std::string::npos;
    };
    // the fuzz input's text: 1024 bytes read, 1027 written
    {
        const std::string t = "1905555351555551" + std::string(44, '5') + std::string(702, '0') + "8" + std::string(172, '0') +
                              "106425761613" + std::string(66, '5') + "4551003 PlN";
        ASSERT_EQ(t.size(), 1024u);
        auto m = money::parse(string(t));
        ASSERT_FALSE(m.has_value());
        EXPECT_EQ(m.error().offset(), 1020u);
        EXPECT_TRUE(too_long_written(m.error())) << m.error().message().as_string_view();
    }
    size_t accepted = 0;
    size_t refused = 0;
    for (const char* code : {"JPY", "PLN", "BHD", "CLF"}) {
        const txt::currency c = C(code);
        const int d = c.digits();
        for (size_t length = 1012; length <= 1025; ++length) {
            const size_t n = length - 4;   // the amount's bytes
            std::vector<std::string> amounts = {
                std::string(n, '1'),
                std::string(n - 2, '1') + ".5",
                "-" + std::string(n - 1, '1'),
                std::string(n - 1, '0') + "1",
                "-0." + std::string(n - 3, '0'),
            };
            if (d > 0) {
                amounts.push_back(std::string(n - 1 - size_t(d), '1') + "." + std::string(size_t(d), '5'));
            }
            for (const auto& amount : amounts) {
                for (bool code_first : {false, true}) {
                    const std::string t = code_first ? std::string(code) + " " + amount : amount + " " + code;
                    ASSERT_EQ(t.size(), length);
                    auto m = money::parse(string(t));
                    if (length > 1024) {
                        ASSERT_FALSE(m.has_value()) << t;
                        EXPECT_EQ(m.error().offset(), 1024u);
                        continue;
                    }
                    const size_t w = written(amount, c);
                    if (w > 1024) {
                        ASSERT_FALSE(m.has_value()) << code << " " << amount.size() << " " << w;
                        EXPECT_TRUE(too_long_written(m.error()));
                        EXPECT_EQ(m.error().offset(), code_first ? length : n);   // the amount's end
                        ++refused;
                        continue;
                    }
                    ASSERT_TRUE(m.has_value()) << code << " " << amount.size() << " " << w;
                    const string out = m->to_string();
                    EXPECT_EQ(out.size(), w);
                    auto again = money::parse(out);
                    ASSERT_TRUE(again.has_value()) << code << " " << amount.size() << " " << w;
                    EXPECT_EQ(*again, *m);
                    EXPECT_EQ(again->to_string(), out);
                    ++accepted;
                }
            }
        }
    }
    // both sides of the bound were reached (counted apart by a model of the
    // written length in Python, and by this run)
    EXPECT_EQ(accepted, 538u);
    EXPECT_EQ(refused, 60u);
}

TEST(Money, ArithmeticWithinOneCurrency) {
    const money a("12.50 PLN"), b("0.75 PLN");
    EXPECT_EQ(text(a + b), "13.25 PLN");
    EXPECT_EQ(text(a - b), "11.75 PLN");
    EXPECT_EQ(text(b - a), "-11.75 PLN");
    EXPECT_EQ(text(-a), "-12.50 PLN");
    EXPECT_EQ(text(a * D("0.23")), "2.8750 PLN");   // exact: 12.50 x 0.23, scale 4
    EXPECT_EQ(text(a * decimal(3)), "37.50 PLN");
    EXPECT_EQ(text(a.div(D("3"))), "4.17 PLN");      // 4.1666.. half-even
    EXPECT_EQ(text(money("0.05 PLN").div(D("2"))), "0.02 PLN");   // 0.025: the tie to the even 2
    EXPECT_EQ(text(money("0.05 PLN").div(D("2"), rounding::half_up)), "0.03 PLN");
    EXPECT_THROW((void)a.div(D("0")), std::domain_error);
    EXPECT_THROW((void)(a * decimal(std::nan(""))), std::invalid_argument);
    money c = a;
    c += b;
    c -= money("1.25 PLN");
    EXPECT_EQ(text(c), "12.00 PLN");
    // two currencies: a program error naming both, never a conversion
    try {
        (void)(a + money("1 EUR"));
        ADD_FAILURE() << "PLN + EUR did not throw";
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("PLN + EUR"), std::string::npos) << e.what();
    }
    EXPECT_THROW((void)(a - money("1 EUR")), std::invalid_argument);
    // money(): the zero of no currency takes the other's
    EXPECT_EQ(text(money() + a), "12.50 PLN");
    EXPECT_EQ(text(a - money()), "12.50 PLN");
    EXPECT_EQ(text(money() - a), "-12.50 PLN");
    money total;
    for (const char* s : {"1.10 PLN", "2.20 PLN", "3.30 PLN"}) {
        total += money(string(s));
    }
    EXPECT_EQ(text(total), "6.60 PLN");
    // comparisons: equal values of one currency, unordered across two
    EXPECT_TRUE(money("1.0 PLN") == money("1.00 PLN"));
    EXPECT_FALSE(money("1 PLN") == money("1 EUR"));
    EXPECT_TRUE(money("1 PLN") < money("2 PLN"));
    EXPECT_EQ(money("1 PLN") <=> money("1 EUR"), std::partial_ordering::unordered);
    EXPECT_FALSE(money("1 PLN") < money("2 EUR"));
    EXPECT_FALSE(money("2 EUR") < money("1 PLN"));
    EXPECT_TRUE(money().zero());
    EXPECT_TRUE(money("-0.01 PLN").negative());
    EXPECT_FALSE(money("0.00 PLN").negative());
}

TEST(Money, DigitsRoundingAndMinorUnits) {
    EXPECT_EQ(money("12.50 PLN").minor_units(), 1250);
    EXPECT_EQ(money("12.5 PLN").minor_units(), 1250);
    EXPECT_EQ(money("1250 JPY").minor_units(), 1250);
    EXPECT_EQ(money("1.234 BHD").minor_units(), 1234);
    EXPECT_EQ(money("-0.01 PLN").minor_units(), -1);
    EXPECT_THROW((void)money("12.505 PLN").minor_units(), std::domain_error);
    EXPECT_THROW((void)money("0.5 JPY").minor_units(), std::domain_error);
    EXPECT_THROW((void)money("92233720368547758.08 PLN").minor_units(), std::domain_error);   // 2^63 units
    EXPECT_EQ(money("92233720368547758.07 PLN").minor_units(), INT64_MAX);
    // round: to the currency's digits
    EXPECT_EQ(text(money("12.505 PLN").round()), "12.50 PLN");
    EXPECT_EQ(text(money("12.515 PLN").round()), "12.52 PLN");
    EXPECT_EQ(text(money("12.505 PLN").round(rounding::half_up)), "12.51 PLN");
    EXPECT_EQ(text(money("-12.505 PLN").round(rounding::floor)), "-12.51 PLN");
    EXPECT_EQ(text(money("1250.5 JPY").round()), "1250 JPY");
    EXPECT_EQ(text(money("1.2345 BHD").round()), "1.234 BHD");
    // cash: CHF to 0.05, HUF to whole forints, PLN as its digits
    EXPECT_EQ(text(money("12.53 CHF").round_cash()), "12.55 CHF");
    EXPECT_EQ(text(money("12.52 CHF").round_cash()), "12.50 CHF");
    EXPECT_EQ(text(money("12.525 CHF").round_cash()), "12.50 CHF");   // 250.5 steps: the even 250
    EXPECT_EQ(text(money("12.575 CHF").round_cash()), "12.60 CHF");   // 251.5 steps: the even 252
    EXPECT_EQ(text(money("-12.53 CHF").round_cash()), "-12.55 CHF");
    EXPECT_EQ(text(money("12.53 CHF").round_cash(rounding::down)), "12.50 CHF");
    EXPECT_EQ(text(money("1234.50 HUF").round_cash()), "1234.00 HUF");   // the tie to the even 1234; shown at HUF's two digits
    EXPECT_EQ(text(money("1235.50 HUF").round_cash()), "1236.00 HUF");
    EXPECT_EQ(text(money("12.345 PLN").round_cash()), "12.34 PLN");
    // conversion: the program's rate, rounded to the target's digits
    EXPECT_EQ(text(math::convert(money("100 EUR"), C("PLN"), D("4.2575"))), "425.75 PLN");
    EXPECT_EQ(text(math::convert(money("100 USD"), C("JPY"), D("149.555"))), "14956 JPY");   // 14955.5: the even 14956
    EXPECT_THROW((void)math::convert(money("1 USD"), C("JPY"), D("0")), std::invalid_argument);
    EXPECT_THROW((void)math::convert(money("1 USD"), C("JPY"), D("-1")), std::invalid_argument);
}

TEST(Money, AllocateExamples) {
    auto parts = [](const char* amount, std::initializer_list<const char*> ratios) {
        vector<decimal> r;
        for (const char* s : ratios) {
            r.push_back(D(s));
        }
        return texts(money(string(amount)).allocate(r));
    };
    using V = std::vector<std::string>;
    EXPECT_EQ(parts("100 PLN", {"1", "1", "1"}), (V{"33.34 PLN", "33.33 PLN", "33.33 PLN"}));
    // 5 groszy by 3:7 — shares 1.5 and 3.5, one grosz left, the tie to the first
    EXPECT_EQ(parts("0.05 PLN", {"3", "7"}), (V{"0.02 PLN", "0.03 PLN"}));
    EXPECT_EQ(parts("-100 PLN", {"1", "1", "1"}), (V{"-33.34 PLN", "-33.33 PLN", "-33.33 PLN"}));
    EXPECT_EQ(parts("1 PLN", {"0", "1", "1"}), (V{"0.00 PLN", "0.50 PLN", "0.50 PLN"}));
    EXPECT_EQ(parts("1 PLN", {"5"}), (V{"1.00 PLN"}));
    // the largest remainder, not the first: 1.00 by 0.2:0.3:0.5 of 0.01 each — exact
    EXPECT_EQ(parts("0.01 PLN", {"0.2", "0.3", "0.5"}), (V{"0.00 PLN", "0.00 PLN", "0.01 PLN"}));
    // 10 JPY by 1:1:1 — 3.33 each, one yen left
    EXPECT_EQ(parts("10 JPY", {"1", "1", "1"}), (V{"4 JPY", "3 JPY", "3 JPY"}));
    // 1.000 BHD by 2:1 — 0.6666 and 0.3333: the larger remainder (the first) gets the fils
    EXPECT_EQ(parts("1 BHD", {"2", "1"}), (V{"0.667 BHD", "0.333 BHD"}));
    // split
    EXPECT_EQ(texts(money("100 PLN").split(3)), (V{"33.34 PLN", "33.33 PLN", "33.33 PLN"}));
    EXPECT_EQ(texts(money("0.02 PLN").split(3)), (V{"0.01 PLN", "0.01 PLN", "0.00 PLN"}));
    EXPECT_EQ(texts(money("-0.02 PLN").split(3)), (V{"-0.01 PLN", "-0.01 PLN", "0.00 PLN"}));
    // 2^20 parts: total / n each, the first total % n a unit more
    const int64_t n = int64_t(1) << 20, total = 100000000;
    auto big = money(total, C("PLN"), std::in_place).split(size_t(n));
    ASSERT_EQ(big.size(), size_t(n));
    EXPECT_EQ(big[0].minor_units(), total / n + 1);
    EXPECT_EQ(big[size_t(total % n) - 1].minor_units(), total / n + 1);
    EXPECT_EQ(big[size_t(total % n)].minor_units(), total / n);
    // the contract
    EXPECT_THROW((void)money("1 PLN").split(0), std::invalid_argument);
    EXPECT_THROW((void)money("1 PLN").split(size_t(n) + 1), std::invalid_argument);
    EXPECT_THROW((void)money("1 PLN").allocate({}), std::invalid_argument);
    EXPECT_THROW((void)money("1 PLN").allocate({D("0"), D("0")}), std::invalid_argument);
    EXPECT_THROW((void)money("1 PLN").allocate({D("1"), D("-1")}), std::invalid_argument);
    EXPECT_THROW((void)money("1 PLN").allocate({D("1"), decimal(std::nan(""))}), std::invalid_argument);
    EXPECT_THROW((void)money("1.005 PLN").allocate({D("1")}), std::domain_error);
    EXPECT_THROW((void)money("1.005 PLN").split(2), std::domain_error);
}

// The property on random cases: the parts sum to the amount exactly, and
// each is its exact share M·r_i/S (a rational, computed apart) cut to a unit
// or one unit above
TEST(Money, AllocateProperty) {
    std::mt19937_64 g(530);
    for (int round = 0; round < 2000; ++round) {
        const int64_t units = int64_t(g() % 2000001) - 1000000;
        const size_t n = 1 + g() % 12;
        vector<decimal> ratios;
        for (size_t i = 0; i < n; ++i) {
            ratios.push_back(decimal(int64_t(g() % 1000), int32_t(g() % 3)));
        }
        ratios[g() % n] += 1;   // not all zero
        const money m(units, C("PLN"), std::in_place);
        auto parts = m.allocate(ratios);
        ASSERT_EQ(parts.size(), n);
        decimal sum, S;
        for (const auto& r : ratios) {
            S += r;
        }
        for (size_t i = 0; i < n; ++i) {
            ASSERT_EQ(parts[i].currency(), C("PLN"));
            const int64_t got = parts[i].minor_units();
            sum += decimal(got);
            // |units|·r_i/S as a rational, against |got|
            const math::rational share = math::rational(decimal(units < 0 ? -units : units).to_rational() * ratios[i].to_rational() / S.to_rational());
            const math::rational g_abs((got < 0 ? -got : got));
            ASSERT_TRUE(g_abs >= share - math::rational(1) && g_abs <= share + math::rational(1)) << round << " " << i;
            ASSERT_TRUE(got == 0 || (got < 0) == (units < 0)) << round;
        }
        ASSERT_TRUE(sum == decimal(units)) << round;
    }
}

TEST(Money, FormatAgainstIcu) {
    // ICU 78's answers (tools/cldr_oracle.cpp, "num <locale> currency/<code> <amount>"); " " is the no-break space
    EXPECT_EQ(std::string(money("12.5 PLN").format(txt::locale("pl")).as_string_view()), "12,50 zł");
    EXPECT_EQ(std::string(money("12.5 PLN").format(txt::locale("en")).as_string_view()), "PLN 12.50");
    EXPECT_EQ(std::string(money("-1234.5 EUR").format(txt::locale("de")).as_string_view()), "-1.234,50 €");
    EXPECT_EQ(std::string(money("1250 JPY").format(txt::locale("ja")).as_string_view()), "￥1,250");
    EXPECT_EQ(std::string(money("1234567.891 USD").format(txt::locale("en")).as_string_view()), "$1,234,567.89");
    EXPECT_EQ(std::string(money("12.55 CHF").format(txt::locale("de-CH")).as_string_view()), "CHF 12.55");
    EXPECT_EQ(std::string(money("1.5 BHD").format(txt::locale("en")).as_string_view()), "BHD 1.500");
    EXPECT_EQ(std::string(money("12.5 PLN").format(txt::locale("en"), txt::currency_display::code).as_string_view()), "PLN 12.50");
    EXPECT_EQ(std::string(money().format(txt::locale("en")).as_string_view()), "0");
}

TEST(Money, TheTextDoorThroughJson) {
    priced p{string("tea"), money("12.50 PLN")};
    auto s = encoding::json::stringify(p);
    ASSERT_TRUE(s);
    EXPECT_EQ(std::string(s->as_string_view()), R"({"name":"tea","price":"12.50 PLN"})");   // a string, never a number
    auto back = encoding::json::parse<priced>(*s);
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->price == p.price);
    EXPECT_FALSE(encoding::json::parse<priced>(string(R"({"name":"tea","price":12.5})")));
    EXPECT_FALSE(encoding::json::parse<priced>(string(R"({"name":"tea","price":"12.50"})")));
    EXPECT_TRUE(money::from_text(string("1 EUR")).has_value());
    EXPECT_FALSE(money::from_text(string("1 EURO")).has_value());
}

// allocate's memory grows with the parts alone: the parts, and two decimals
// per part while it runs (Debug: managed memory is counted there)
TEST(Money, AllocateMemoryPerPart) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto ratios = [](size_t n) {
        vector<decimal> r;
        for (size_t i = 0; i < n; ++i) {
            r.push_back(decimal(int64_t(1 + i % 7)));
        }
        return r;
    };
    const money m("1000000.00 PLN");
    // a part: a money of 32 bytes in the result, and while it runs a
    // big_integer (8) and a decimal (24) per part plus the sort's index (4);
    // a vector doubling holds up to twice its size
    EXPECT_MEMORY_LINEAR(ratios, [&](const vector<decimal>& r) { return m.allocate(r).size(); },
                         memory_linearity::Options{.n = 20000, .peak_per_unit = 2 * 32 + 2 * 8 + 2 * 24 + 8, .allocated_per_unit = 4 * (32 + 8 + 24 + 4),
                                                   .which = memory_linearity::memory::managed});
}

// The boundaries that the mutants of src/math/money.cpp the proof's domain
// ended and these tests let through (DESIGN 1337, the mutation run at
// bed3bbb21) showed missing: parse's reasons for an empty text and a byte
// that is no digit (parse_error/message.md: "not a digit in base " and the
// base), money()'s cash rounding (round_cash.md: returned as it is),
// allocate's count of ratios at 2^20 and one past it and a ratio negative or
// not finite (allocate.md), div by a divisor not finite (div.md), and the
// display format() is given (format.md's example: the code where the symbol
// would be "$").
TEST(Money, TheBoundariesTheMutantsShowed) {
    auto e = money::parse(string_view(""));
    ASSERT_FALSE(e);
    EXPECT_EQ(std::string(e.error().message().as_string_view()), "empty text at byte 0");
    auto d = money::parse(string_view("12,50 PLN"));
    ASSERT_FALSE(d);
    EXPECT_EQ(std::string(d.error().message().as_string_view()), "not a digit in base 10 at byte 2");

    const money none_rounded = money().round_cash();
    EXPECT_FALSE(none_rounded.currency());
    EXPECT_TRUE(none_rounded.amount().identical(decimal()));
    EXPECT_EQ(text(none_rounded), "0");

    const money m("12.51 PLN");
    vector<decimal> most(size_t(1) << 20, decimal(1));
    EXPECT_EQ(m.allocate(most).size(), size_t(1) << 20);
    most.push_back(decimal(1));
    EXPECT_THROW((void)m.allocate(most), std::invalid_argument);
    EXPECT_THROW((void)m.allocate({decimal(1), decimal(-1)}), std::invalid_argument);
    EXPECT_THROW((void)m.allocate({decimal(1), decimal::nan()}), std::invalid_argument);
    EXPECT_THROW((void)m.allocate({decimal(1), decimal::infinity()}), std::invalid_argument);

    EXPECT_THROW((void)m.div(decimal::nan()), std::invalid_argument);
    EXPECT_THROW((void)m.div(decimal::infinity()), std::invalid_argument);
    EXPECT_THROW((void)m.div(-decimal::infinity()), std::invalid_argument);

    const money usd("1234567.891 USD");
    EXPECT_EQ(std::string(usd.format(txt::locale("en"), txt::currency_display::code).as_string_view()), "USD 1,234,567.89");
    EXPECT_EQ(std::string(usd.format(txt::locale("en"), txt::currency_display::symbol).as_string_view()), "$1,234,567.89");
}

// The mutants of parse that only the proof's domain ended in the second run
// (DESIGN 1337), each a boundary of parse.md's grammar and of
// parse_error/README.md's sentences: the codes at the ends of the letters, a
// code in front too short or with a byte that is no letter, refused at byte 0
// before the amount is read; a text with no code, refused as a code at its
// end; the two reasons where a digit is wanted; a text read as a view whose
// next byte in memory would extend it; and texts whose value to_string writes
// in exactly 1024 bytes (read) or 1025 (refused at the amount's end).
TEST(Money, TheBoundariesOfParseTheDomainShowed) {
    auto said = [](string_view t) {
        auto m = money::parse(t);
        EXPECT_FALSE(m.has_value()) << t;
        return m ? std::string() : std::string(m.error().message().as_string_view());
    };
    auto read = [](string_view t) {
        auto m = money::parse(t);
        EXPECT_TRUE(m.has_value()) << t;
        return m ? text(*m) : std::string();
    };
    EXPECT_EQ(read("AUD 1"), "1.00 AUD");
    EXPECT_EQ(read("1 aud"), "1.00 AUD");
    EXPECT_EQ(read("ZAR 1"), "1.00 ZAR");
    EXPECT_EQ(read("zar 1"), "1.00 ZAR");
    EXPECT_EQ(read("1 ZAR"), "1.00 ZAR");

    // "no digits after the sign" below, where the grammar wants a digit and the text has none (after a sign, a
    // point, the code in front, or at the end): the reason money/parse.md gives for it
    const std::string code_first = "PLN -5";
    EXPECT_EQ(said(string_view(code_first.data(), 3)), "not a currency code of three letters at byte 0");
    EXPECT_EQ(said(string_view(code_first.data(), 4)), "no digits after the sign at byte 4");
    EXPECT_EQ(said("P1N x"), "not a currency code of three letters at byte 0");
    EXPECT_EQ(said("PL1 x"), "not a currency code of three letters at byte 0");
    EXPECT_EQ(said("12.50"), "not a currency code of three letters at byte 5");

    EXPECT_EQ(said("- PLN"), "no digits after the sign at byte 1");
    EXPECT_EQ(said("-x PLN"), "not a digit in base 10 at byte 1");
    EXPECT_EQ(said("12. PLN"), "no digits after the sign at byte 3");
    EXPECT_EQ(said("12.x PLN"), "not a digit in base 10 at byte 3");
    EXPECT_EQ(said("PLN 12."), "no digits after the sign at byte 7");
    EXPECT_EQ(said(" PLN"), "no digits after the sign at byte 0");

    const std::string longer = "PLN 5.55";
    EXPECT_EQ(read(string_view(longer.data(), 5)), "5.00 PLN");
    EXPECT_EQ(read(string_view(longer.data(), 7)), "5.50 PLN");
    const std::string whole = "PLN 55";
    EXPECT_EQ(read(string_view(whole.data(), 5)), "5.00 PLN");

    // to_string drops the zeros in front and adds ".00": 1017 digits and the
    // point, two zeros and " PLN" are 1024 bytes; with a sign 1016 digits
    const std::string ones(1017, '1');
    EXPECT_EQ(read(std::string("0") + ones + " PLN").size(), 1024u);
    EXPECT_EQ(read(std::string("-0") + ones.substr(1) + " PLN").size(), 1024u);
    EXPECT_EQ(said(std::string("-") + ones + ".0 PLN"), "text longer than 1024 bytes as to_string writes it at byte 1020");
    EXPECT_EQ(said(ones + "1.0 PLN"), "text longer than 1024 bytes as to_string writes it at byte 1020");

    // div of money() is the zero of no currency at scale 0 (div.md)
    EXPECT_EQ(money().div(decimal(2)).amount().scale(), 0);
}

// The items the proof of money left open (DESIGN 1337, 1346). convert
// checks its arguments before it rounds (convert.md, Exceptions): into no
// currency is invalid_argument whatever the rounding, never the rounding's
// domain_error of rounding::unnecessary, and a rate that is not above zero
// is told before the currency; rounding::unnecessary on a product not exact
// at the digits of a currency is domain_error. div's domain_error under
// rounding::unnecessary (div.md) and its zero of no currency at scale 0.
TEST(Money, ConvertAndDivRefuseInTheirPagesOrder) {
    auto refused = [](auto f) -> std::string {
        try {
            f();
        } catch (const std::invalid_argument& e) {
            return std::string("invalid_argument: ") + e.what();
        } catch (const std::domain_error&) {
            return "domain_error";
        }
        return "none";
    };
    const money pln("1 PLN");
    EXPECT_EQ(refused([&] { (void)math::convert(pln, txt::currency(), D("0.333"), rounding::unnecessary); }),
              "invalid_argument: sgcl::math::convert: into no currency (money() is the zero of none)");
    EXPECT_EQ(refused([&] { (void)math::convert(pln, txt::currency(), D("4")); }),
              "invalid_argument: sgcl::math::convert: into no currency (money() is the zero of none)");
    EXPECT_EQ(refused([&] { (void)math::convert(pln, txt::currency(), D("0"), rounding::unnecessary); }),
              "invalid_argument: sgcl::math::convert: a rate that is not finite and above zero");
    EXPECT_EQ(refused([&] { (void)math::convert(pln, C("JPY"), D("0.5"), rounding::unnecessary); }), "domain_error");
    EXPECT_EQ(refused([&] { (void)math::convert(pln, C("JPY"), D("2"), rounding::unnecessary); }), "none");
    EXPECT_EQ(text(math::convert(money(), C("JPY"), D("2"))), "0 JPY");   // money() converts to the zero of to
    // div: rounding::unnecessary refuses a quotient not exact at the digits
    EXPECT_EQ(refused([&] { (void)pln.div(D("3"), rounding::unnecessary); }), "domain_error");
    EXPECT_EQ(text(pln.div(D("4"), rounding::unnecessary)), "0.25 PLN");
    EXPECT_EQ(refused([&] { (void)pln.div(D("0"), rounding::unnecessary); }), "domain_error");
    // the zero of no currency divides to the zero of none at scale 0, its scale
    // as it was dropped: at 2 it is "0.00", the quotient "0"
    const money none_at_2 = money() * D("1.00");
    EXPECT_EQ(text(none_at_2), "0.00");
    EXPECT_FALSE(none_at_2.div(D("3")).currency());
    EXPECT_TRUE(none_at_2.div(D("3")).amount().identical(decimal()));
    EXPECT_EQ(text(none_at_2.div(D("3"), rounding::unnecessary)), "0");
}

// The sentences txt's pages give and money's proof rests on (P-currency):
// over every code of three ASCII letters, parse gives a currency, digits()
// is 0 to 4 (digits.md), cash_digits() too, and cash_increment() is 0, 5 or
// 50 (cash_increment.md); no currency has two digits and no step; parse
// refuses every other text (parse.md): empty, two letters, four, a digit, a
// space before or after the three letters, a letter outside ASCII
TEST(Money, TheCurrencyFactsItRestsOn) {
    std::set<int> digits, cash, steps;
    size_t codes = 0;
    for (char a = 'A'; a <= 'Z'; ++a) {
        for (char b = 'A'; b <= 'Z'; ++b) {
            for (char c = 'A'; c <= 'Z'; ++c) {
                const char code[3] = {a, b, c};
                auto cur = txt::currency::parse(string_view(code, 3));
                ASSERT_TRUE(cur.has_value()) << std::string(code, 3);
                ++codes;
                digits.insert(cur->digits());
                cash.insert(cur->cash_digits());
                steps.insert(cur->cash_increment());
            }
        }
    }
    EXPECT_EQ(codes, 26u * 26u * 26u);
    EXPECT_EQ(digits, (std::set<int>{0, 2, 3, 4}));
    EXPECT_GE(*cash.begin(), 0);
    EXPECT_LE(*cash.rbegin(), 4);
    EXPECT_EQ(steps, (std::set<int>{0, 5, 50}));
    EXPECT_EQ(txt::currency().digits(), 2);
    EXPECT_EQ(txt::currency().cash_increment(), 0);
    for (const char* other : {"", "PL", "PLNX", "P1N", "1PL", " PLN", "PLN ", "PL N", "\xc5\x81PL"}) {
        EXPECT_FALSE(txt::currency::parse(string_view(other)).has_value()) << other;
    }
}

// A move hands the amount on and leaves money() behind, the zero of no
// currency, as a default-constructed money (money.md (7), operator_assign.md
// (2), README Rules; RULES 4), whatever was moved from: an amount int64_t's
// minor units hold or one past them, a zero, money() itself; by construction
// and by assignment. The moved-from money works as money(); a money moved
// into itself keeps its value; a copy leaves its source as it was
TEST(Money, AMoveLeavesTheZeroOfNoCurrency) {
    vector<money> values = {money("12.50 PLN"), money("-0.005 USD"), money("123456789012345678901234567890.25 PLN"),
                            money("0 JPY"), money(), money() * D("1.00")};
    for (const auto& value : values) {
        money from = value;
        money to = std::move(from);
        EXPECT_TRUE(to.amount().identical(value.amount()) && to.currency() == value.currency()) << text(value);
        EXPECT_FALSE(from.currency()) << text(value);
        EXPECT_TRUE(from.amount().identical(decimal())) << text(value);
        EXPECT_EQ(text(from), "0");
        money source = value;
        money target("1 EUR");
        target = std::move(source);
        EXPECT_TRUE(target.amount().identical(value.amount()) && target.currency() == value.currency()) << text(value);
        EXPECT_FALSE(source.currency()) << text(value);
        EXPECT_TRUE(source.amount().identical(decimal())) << text(value);
        source += money("1 CHF");   // money() takes the other's currency
        EXPECT_EQ(text(source), "1.00 CHF");
        money self = value;
        money& alias = self;
        self = std::move(alias);
        EXPECT_TRUE(self.amount().identical(value.amount()) && self.currency() == value.currency()) << text(value);
        money copied = value;
        money copy = copied;
        EXPECT_TRUE(copied.amount().identical(value.amount()) && copied.currency() == value.currency());
        EXPECT_TRUE(copy == value);
    }
    static_assert(std::is_nothrow_move_constructible_v<money> && std::is_nothrow_move_assignable_v<money>);
}

// format_value: {} writes to_string's text (to_string.md) in its field, the
// width in bytes (the text is ASCII), right-aligned by default; the
// expected fields are built here from the text and the spec (format_value.md)
TEST(Money, FormatValueIsToStringInItsField) {
    auto f = [](const money& m) {
        return std::string(txt::format("{}", m).as_string_view());
    };
    // the differential: {} against to_string over amounts of every shape
    vector<money> values = {money(), money() * D("1.00"), money() * decimal(int64_t(1), int32_t(-2)),
                            money("12.5 PLN"), money("-0.005 USD"), money("1250 JPY"), money("1.5 BHD"),
                            money("0.0001 CLF"), money("-0 PLN"), money("0 JPY"), money("1 QQQ"),
                            money(decimal(int64_t(1), int32_t(-3)), C("JPY")),
                            money(decimal(int64_t(-1), int32_t(-3)), C("PLN")),
                            money(decimal(int64_t(0), int32_t(-3)), C("PLN")),
                            money(decimal(int64_t(0), int32_t(-3)), C("JPY")),
                            money(D("123456789012345678901234567890123456789.25"), C("PLN")),
                            money(D("-99999999999999999999999999999999999999"), C("BHD")),
                            money(D("0.000000000000000000000000000000000000000001"), C("CLF")),
                            money(INT64_MAX, C("PLN"), std::in_place), money(INT64_MIN, C("CLF"), std::in_place)};
    std::mt19937_64 g(1346);
    const char* codes[] = {"JPY", "PLN", "BHD", "CLF", "QQQ"};
    for (int i = 0; i < 400; ++i) {
        const int64_t units = int64_t(g() % 2000001) - 1000000;
        values.push_back(money(decimal(units, int32_t(g() % 9) - 3), C(codes[g() % 5])));
    }
    for (const auto& m : values) {
        EXPECT_EQ(f(m), text(m));
    }
    // the largest text parse reads (1024 bytes) and a longer one arithmetic makes
    const money widest(string(std::string(1020, '9') + " JPY"));
    EXPECT_EQ(f(widest), text(widest));
    EXPECT_EQ(f(widest).size(), 1024u);
    const money longer = widest * widest.amount();
    EXPECT_EQ(f(longer), text(longer));
    EXPECT_EQ(f(longer).size(), 2044u);
    EXPECT_EQ(std::string(txt::format("{:>1030}", widest).as_string_view()), std::string(6, ' ') + text(widest));
    // the field: "12.50 PLN" is 9 bytes; a width below and at it changes nothing
    const money m("12.5 PLN");
    auto field = [&](const char* spec) {
        return std::string(txt::format(txt::runtime(spec), m).value().as_string_view());
    };
    EXPECT_EQ(field("{:5}"), "12.50 PLN");
    EXPECT_EQ(field("{:9}"), "12.50 PLN");
    EXPECT_EQ(field("{:<9}"), "12.50 PLN");
    EXPECT_EQ(field("{:10}"), " 12.50 PLN");   // right by default, as a number's
    EXPECT_EQ(field("{:12}"), "   12.50 PLN");
    EXPECT_EQ(field("{:<12}"), "12.50 PLN   ");
    EXPECT_EQ(field("{:>12}"), "   12.50 PLN");
    EXPECT_EQ(field("{:^12}"), " 12.50 PLN  ");   // the odd one after
    EXPECT_EQ(field("{:*^13}"), "**12.50 PLN**");
    EXPECT_EQ(field("{:\xe2\x82\xac<11}"), "12.50 PLN\xe2\x82\xac\xe2\x82\xac");   // a fill of three bytes
    EXPECT_EQ(field("{:\xc2\xb7^12}"), "\xc2\xb7" "12.50 PLN" "\xc2\xb7\xc2\xb7");   // two bytes, the odd one after
    EXPECT_EQ(field("{:+}"), "12.50 PLN");      // the sign changes nothing
    EXPECT_EQ(field("{:010}"), " 12.50 PLN");   // nor '0': the fill stays
    EXPECT_EQ(field("{:#}"), "12.50 PLN");
    EXPECT_EQ(std::string(txt::format("{:>4}|{:<4}|", money(), money()).as_string_view()), "   0|0   |");
    EXPECT_EQ(std::string(txt::format("[{:^9}]", money("-1 JPY")).as_string_view()), "[ -1 JPY  ]");
    // no type and no precision
    for (const char* refused : {"{:x}", "{:d}", "{:s}", "{:.2}", "{:e}", "{:?}"}) {
        EXPECT_FALSE(txt::format(txt::runtime(refused), m).has_value()) << refused;
    }
    // into a buffer of the caller's: the size whatever fits
    char room[4];
    EXPECT_EQ(txt::format_to(span<char>(room, sizeof room), "{:>12}", m), 12u);
    EXPECT_EQ(std::string(room, 4), "   1");
    static_assert(noexcept(format_value(std::declval<txt::format_sink&>(), std::declval<const money&>(), txt::format_spec{})));
}
