//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The findings of the code audit of 2026-10 in math (DESIGN 540, package
// P14, .agent/review-code-math-hash.md 1-8; 9 is in tests/hash/consistent.cpp):
// each test failed on the code before its repair — by its value, by its
// time in an optimized build without a sanitizer, by std::terminate, or
// under TSan (6, where its runtime intercepts lgamma: Linux) — and holds
// the boundaries of the repair; TrimScaleAgainstADigitAtATime,
// ParseOfDecimalsAgainstTheGcd and the first half of
// FormatsWithDigitsAgainstTheExactDecimal guard that the faster roads give
// the old results, and pass on the old code too.
// ShortestTextsAgainstTheDefinition holds the shortest text to its
// definition and failed on the old code (and on the first repair) where the
// interval holds a power of ten: its digits were counted from the upper
// end's first one, so 2^63 at 3 bits wrote 1e+19 where 9e+18, one digit
// too, is nearer.
//   1 big_float::parse took a binary exponent to ±2^33, and the shortest
//     text of a far exponent converted two numbers of all its digits;
//   2 big_float::parse was noexcept and threw from rounding::unnecessary;
//   3 decimal::trim_scale was quadratic in the zeros it dropped;
//   4 2^63 times -1 in place stayed a limb, not INT64_MIN;
//   5 rational::parse of a long decimal reduced it by a quadratic gcd;
//   6 next_poisson and next_binomial wrote the global signgam (TSan);
//   7 int_rect cut a width past INT32_MAX to an empty one, int_point's
//     arithmetic overflowed (undefined);
//   8 easing::steps(INT32_MAX, jump_both) overflowed an int.
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/common/linearity.h>

#include <chrono>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <type_traits>

using math::big_float;
using math::big_integer;
using math::decimal;
using math::rational;

namespace {
    // the time bounds hold in an optimized build without a sanitizer
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SGCL_AUDIT_SANITIZED 1
#endif
#endif
#if defined(NDEBUG) && !defined(SGCL_AUDIT_SANITIZED)
    constexpr bool Optimized = true;
#else
    constexpr bool Optimized = false;
#endif

    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    // Whether f() is a constant expression: a signed overflow (undefined)
    // is not one, a wrap through unsigned arithmetic is
    template<class F>
    constexpr bool constant_call(F) {
        return requires { typename std::integral_constant<int32_t, F{}()>; };
    }
}

//----------------------------------------------------------------------------
// 1. big_float::parse: the binary exponent, and the shortest text's work
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, BigFloatBinaryExponentPastTheDecimalReach) {
    // 16 bytes asked for 2^-2000000000, whose exact decimal has 1.4 billion
    // digits (its shortest text needs a power of ten of 600 million):
    // to_string took hours
    auto v = big_float::parse("0x1p-2000000000");
    ASSERT_FALSE(v.has_value());
    EXPECT_EQ(str(v.error().message()), "a binary exponent past 3400000 at byte 4");
    EXPECT_EQ(v.error().offset(), 4u);
    EXPECT_FALSE(big_float::parse("0x1p+2000000000").has_value());
    EXPECT_FALSE(big_float::parse("0x1p3400001").has_value());
    EXPECT_FALSE(big_float::parse("-0x1.8p-3400001").has_value());
    EXPECT_FALSE(big_float::parse("0x1p99999999999999999999").has_value());
    // the limit itself reads, either way
    EXPECT_EQ(big_float::parse("0x1p3400000").value().exponent(), 3400001);
    EXPECT_EQ(big_float::parse("0x1p-3400000").value().exponent(), -3399999);
    // what to_hex writes of a decimal within its million reads back
    for (const char* text : {"1e-1000000", "-9.99e999999", "1e1000000"}) {
        big_float x = big_float::parse(text).value();
        auto back = big_float::parse(x.to_hex());
        ASSERT_TRUE(back.has_value()) << text;
        EXPECT_EQ(*back, x) << text;
    }
    // the decimal limit is unchanged
    EXPECT_EQ(str(big_float::parse("1e1000001").error().message()), "an exponent past a million at byte 2");
}

TEST(MathAudit_Tests, ShortestTextOfAFarExponentInTime) {
    // 10 bytes: the shortest text of 10^±1000000 converted two numbers of
    // 2.3 million digits to print one; now one power of ten and numbers of
    // the precision's digits
    big_float tiny = big_float::parse("1e-1000000").value();
    big_float huge = big_float::parse("-1e1000000").value();
    big_float odd = big_float::parse("0x1.fffffffffffffffep-3300000").value();
    const string a = tiny.to_string();
    const string b = huge.to_string();
    const string c = odd.to_scientific();
    EXPECT_EQ(str(a), "1e-1000000");
    EXPECT_EQ(str(b), "-1e+1000000");
    // the shortest reads back to the value (its exponent, about -993399, within the million)
    EXPECT_EQ(big_float::parse(c).value(), odd);
    // against the clock no more (RULES, tests under load): against
    // reading the same decimals, which takes the same power of ten (9-16 ms
    // each, measured 2026-10-14: the ratio 0.8); the two numbers of 2.3
    // million digits a text printed before took 420 ms each, 70 times that
    EXPECT_TIME_RATIO([] { return big_float::parse("1e-1000000").has_value() + big_float::parse("-1e1000000").has_value() + big_float::parse("1e-993399").has_value(); },
                      [&] { return tiny.to_string().size() + huge.to_string().size() + odd.to_scientific().size(); }, 8.0,
                      linearity::Options{.repeats = 3});
}

namespace {
    // The shortest decimal by its definition, for a value not below zero:
    // the fewest significant digits k at which the exact value rounded to
    // k digits — the nearer of the two neighbours first, then the other —
    // reads back at the precision (parse decides what reads back: the
    // rounding's own interval, a quarter below a power of two, the ends
    // in for an even mantissa)
    decimal shortest_by_definition(const big_float& x) {
        decimal exact = x.to_decimal();
        for (int32_t k = 1;; ++k) {
            decimal down = exact.round_precision(k, rounding::down);
            decimal up = exact.round_precision(k, rounding::up);
            decimal nearest = exact.round_precision(k, rounding::half_even);
            decimal other = nearest == down ? up : down;
            for (const decimal& d : {nearest, other}) {
                if (big_float(d, x.precision()) == x) {
                    return d;
                }
            }
        }
    }
}

TEST(MathAudit_Tests, ShortestTextsAgainstTheDefinition) {
    // the shortest digits taken at a scale of the precision's (not of all
    // the value's digits) are the digits of the definition: doubles over
    // their normal range, the powers of two (a quarter below), and values
    // at other precisions, whole numbers and far exponents among them
    std::mt19937_64 g(77);
    auto check = [](const big_float& x) {
        decimal want = shortest_by_definition(x);
        decimal got = decimal::parse(x.to_scientific()).value();
        ASSERT_EQ(got, want) << str(x.to_hex()) << " at " << x.precision() << ": " << str(x.to_scientific());
        ASSERT_EQ(decimal::parse(x.to_string()).value(), want);
    };
    for (int i : range(64)) {
        check(big_float(std::ldexp(1.0, -1022 + i * 31)));
        check(big_float(std::nextafter(std::ldexp(1.0, -1022 + i * 31), 0.0)));
    }
    for (int i : range(3000)) {
        (void)i;
        uint64_t bits = (g() & 0x000fffffffffffffull) | (uint64_t(1 + g() % 2046) << 52);
        double d;
        std::memcpy(&d, &bits, sizeof d);
        check(big_float(d));
    }
    // an interval holding a power of ten: one digit either side, the nearer
    // below it (Go's big.Float writes these too)
    EXPECT_EQ(str(big_float::parse("0x1p63", 3).value().to_scientific()), "9e+18");
    EXPECT_EQ(str(big_float::parse("1e-300", 3).value().to_scientific()), "9e-301");
    EXPECT_EQ(str(big_float::parse("0x1p63", 3).value().to_string()), "9000000000000000000");
    for (uint32_t p : {1u, 2u, 3u, 24u, 64u, 113u, 200u}) {
        for (const char* text : {"0.1", "123.456", "1e-300", "9.999999999999999999e99", "0x1p-1074", "0x1.ffffp+5000",
                                 "12345678901234567890123", "0x1p63", "0x1p64", "2.5", "1e-1000", "0x1.8p-30000"}) {
            check(big_float::parse(text, p).value());
        }
    }
}

TEST(MathAudit_Tests, FormatsWithDigitsAgainstTheExactDecimal) {
    // {:.3e}, {:.3f}, {:.3g} rounded the exact decimal of the value (to_decimal,
    // 5^3400000 for 12 bytes of text); now a decimal at the scale the
    // rounding reaches, with a sticky digit: the same digits
    for (const char* text : {"0.1", "123.456", "-2.5", "0.125", "1e-300", "9.9999999999e99", "0x1p-1074", "0x1.ffffp+500",
                             "12345678901234567890123", "0x1.8p-3000", "1e-6", "0.00049999999", "999.9996", "0.5"}) {
        for (uint32_t p : {1u, 2u, 24u, 53u, 64u, 200u}) {
            big_float x = big_float::parse(text, p).value();
            decimal exact = x.to_decimal().abs();
            for (int digits : {0, 1, 2, 3, 5, 10, 17, 30}) {
                std::string spec = "{:." + std::to_string(digits);
                decimal e = decimal::parse(txt::format(txt::runtime(string(spec + "e}")), x).value()).value();
                decimal f = decimal::parse(txt::format(txt::runtime(string(spec + "f}")), x).value()).value();
                decimal g = decimal::parse(txt::format(txt::runtime(string(spec + "g}")), x).value()).value();
                EXPECT_EQ(e.abs(), exact.round_precision(digits + 1)) << text << " at " << p << " " << digits;
                EXPECT_EQ(f.abs(), exact.rescale(digits)) << text << " at " << p << " " << digits;
                EXPECT_EQ(g.abs(), exact.round_precision(std::max(digits, 1))) << text << " at " << p << " " << digits;
            }
        }
    }
    // a far exponent: a few divisions, not a decimal of a million digits
    big_float far = big_float::parse("0x1.3p-3300000").value();
    const string e = txt::format("{:.3e}", far);
    const string g = txt::format("{:.30g}", -far);
    // within half a unit of the 4th and of the 30th digit of the value
    // (the shortest text's 20 digits are within 2^-64 of it)
    decimal shortest = decimal::parse(far.to_scientific()).value();
    decimal e3 = decimal::parse(e).value();
    decimal g30 = decimal::parse(g).value();
    EXPECT_LE((e3 - shortest).abs() * 1000, shortest);
    EXPECT_LE((g30 + shortest).abs() * decimal(1'000'000'000'000'000'000LL), shortest);
    EXPECT_EQ(str(g).substr(0, 1), "-");
    // against reading a decimal of that exponent twice, which takes the same
    // power of ten, not against the clock (RULES, tests under load):
    // about as long (18 ms both, measured 2026-10-14); the exact decimal of
    // a million digits and more before, a conversion of 400 ms and more
    EXPECT_TIME_RATIO([] { return big_float::parse("1e-993399").has_value() + big_float::parse("-1e-993399").has_value(); },
                      [&] { return txt::format("{:.3e}", far).size() + txt::format("{:.30g}", -far).size(); }, 8.0,
                      linearity::Options{.repeats = 3});
}

//----------------------------------------------------------------------------
// 2. big_float::parse with rounding::unnecessary, and a precision of 0
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, ParseNotExactIsAnErrorOfTheText) {
    // was noexcept and threw domain_error from the rounding: std::terminate,
    // the text deciding whether the process died
    auto v = big_float::parse("0.1", 64, rounding::unnecessary);
    ASSERT_FALSE(v.has_value());
    EXPECT_EQ(str(v.error().message()), "not exact in the precision at byte 3");
    EXPECT_EQ(v.error().offset(), 3u);
    auto h = big_float::parse("0x1.001p0", 8, rounding::unnecessary);   // 13 bits into 8
    ASSERT_FALSE(h.has_value());
    EXPECT_EQ(h.error().offset(), 9u);
    EXPECT_FALSE(big_float::parse("1/3", 200, rounding::unnecessary).has_value());
    EXPECT_FALSE(big_float::parse("257", 8, rounding::unnecessary).has_value());
    // exact texts read, at the fewest bits that hold them
    EXPECT_EQ(big_float::parse("0.5", 1, rounding::unnecessary).value(), big_float(0.5));
    EXPECT_EQ(big_float::parse("0x1.8p3", 2, rounding::unnecessary).value(), big_float(12));
    EXPECT_EQ(big_float::parse("256", 1, rounding::unnecessary).value(), big_float(256));
    EXPECT_EQ(big_float::parse("3/4", 2, rounding::unnecessary).value(), big_float(0.75));
    EXPECT_EQ(big_float::parse("1.25e2", 7, rounding::unnecessary).value(), big_float(125));
    EXPECT_EQ(big_float::parse("1.0000000000000000000000000000", 1, rounding::unnecessary).value(), big_float(1));
    EXPECT_TRUE(big_float::parse("-0", 1, rounding::unnecessary).value().signbit());
    EXPECT_TRUE(big_float::parse("-Inf", 1, rounding::unnecessary).value().is_infinite());
    // the other modes round as before
    EXPECT_EQ(big_float::parse("0.1", 64).value(), big_float(rational(1, 10), 64));
    // a precision of 0 stays an error of the program, in every mode and form
    EXPECT_THROW(big_float::parse("0x1p0", 0), std::invalid_argument);
    EXPECT_THROW(big_float::parse("1", 0), std::invalid_argument);
    EXPECT_THROW(big_float::parse("0.1", 0, rounding::unnecessary), std::invalid_argument);
    EXPECT_THROW(big_float::parse("0x1.001p0", 0, rounding::unnecessary), std::invalid_argument);
    EXPECT_EQ(big_float::parse("0", 0).value().precision(), 0u);
    EXPECT_EQ(big_float::parse("0x0p5", 0).value().precision(), 0u);
    // an error of the data is still a value at a precision of 0
    EXPECT_FALSE(big_float::parse("x", 0).has_value());
    EXPECT_FALSE(noexcept(big_float::parse(string("1"))));
}

//----------------------------------------------------------------------------
// 3. decimal::trim_scale (and the zeros of div_precision and sqrt)
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, TrimScaleOfMillionsOfZerosInTime) {
    // one division for every 18 zeros, each over the whole number: 15 s and
    // 46 GB of garbage for "1." and two million zeros
    size_t zeros = Optimized ? 2'000'000 : 200'000;
    decimal d = decimal::parse(string("1." + std::string(zeros, '0'))).value();
    ASSERT_EQ(size_t(d.scale()), zeros);
    EXPECT_TRUE(d.trim_scale().identical(decimal(1)));
    // as growth, not against the clock (RULES, tests under load):
    // 16 times the zeros, about 70 times the time (the big numbers'
    // multiplication, n^1.5: 8.4 for 4 times, measured 2026-10-14); a
    // division over the whole number for every 18 zeros before, n^2: 256
    EXPECT_LINEAR([](size_t n) { return decimal::parse(string("1." + std::string(n, '0'))).value(); },
                  [](const decimal& x) { return x.trim_scale().scale(); },
                  linearity::Options{.n = 5000, .factor = 16, .max_ratio = 140, .max_n = Optimized ? 2'000'000 : 200'000, .repeats = 3});
    // the zeros of the whole part stay: only the scale goes to 0
    decimal f = decimal::parse(string("-5" + std::string(zeros / 2, '0') + ".0")).value();
    decimal ft = f.trim_scale();
    EXPECT_EQ(ft.scale(), 0);
    EXPECT_EQ(ft, f);
    EXPECT_EQ(ft.unscaled(), -(big_integer(5) * big_integer(10).pow(int64_t(zeros / 2))));
}

TEST(MathAudit_Tests, TrimScaleAgainstADigitAtATime) {
    // the zeros found by squared powers of ten are the zeros one at a time:
    // long unscaled parts (past 128 bits) with k zeros at scales above, at
    // and below k, every count about the steps of the search
    std::mt19937_64 g(3);
    for (int k : {0, 1, 2, 3, 7, 8, 15, 16, 17, 18, 19, 31, 32, 33, 36, 37, 63, 64, 65, 100, 127, 128, 129, 1000}) {
        for (int extra : {-5, -1, 0, 1, 40}) {
            std::string digits = std::to_string(1 + g() % 9);
            for (int i : range(45)) {
                (void)i;
                digits += char('0' + g() % 10);
            }
            if (digits.back() == '0') {
                digits.back() = '7';
            }
            int scale = std::max(0, k + extra);
            std::string text = digits + std::string(size_t(k), '0');
            text.insert(text.size() - size_t(scale), ".");   // scale <= k + 40 < the length
            decimal d = decimal::parse(string(text)).value();
            ASSERT_EQ(d.scale(), scale);
            // the expected: the digits with min(k, scale) zeros dropped
            int dropped = std::min(k, scale);
            big_integer unscaled = big_integer::parse(string(digits)).value() * big_integer(10).pow(int64_t(k - dropped));
            decimal want(unscaled, int32_t(scale - dropped));
            decimal got = d.trim_scale();
            EXPECT_TRUE(got.identical(want)) << text;
            EXPECT_TRUE((-d).trim_scale().identical(-want)) << text;
        }
    }
    // exact quotients and roots strip their zeros the same way (to their ideal scale)
    EXPECT_TRUE(decimal::parse("1" + string(std::string(60, '0'))).value().div_precision(decimal(4), 100)
                    .identical(decimal(big_integer(25) * big_integer(10).pow(58), 0)));
    EXPECT_TRUE(decimal(big_integer(10).pow(80), 0).sqrt(100).identical(decimal(big_integer(10).pow(40), 0)));
}

//----------------------------------------------------------------------------
// 4. big_integer: 2^63 times -1 in place
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, TwoToThe63TimesMinusOneIsSmall) {
    // the in-place product kept the limb with a negative sign: == with
    // INT64_MIN false, to_int64 none, another hash
    big_integer x(uint64_t(1) << 63);
    x *= -1;
    EXPECT_EQ(x, big_integer(INT64_MIN));
    EXPECT_EQ(x.to_int64(), INT64_MIN);
    EXPECT_EQ(std::hash<big_integer>()(x), std::hash<big_integer>()(big_integer(INT64_MIN)));
    big_integer y = big_integer(1) << 63;
    y *= big_integer(-1);
    EXPECT_EQ(y, big_integer(INT64_MIN));
    EXPECT_EQ(str(y.to_string()), "-9223372036854775808");
    // the other ways round stay as they were
    big_integer z(INT64_MIN);
    z *= -1;
    EXPECT_EQ(z, big_integer(uint64_t(1) << 63));
    EXPECT_FALSE(z.to_int64().has_value());
    big_integer w(uint64_t(1) << 63);
    w *= 1;
    EXPECT_EQ(w, big_integer(uint64_t(1) << 63));
    EXPECT_FALSE(w.to_int64().has_value());
    big_integer m(UINT64_MAX);
    m *= -1;
    EXPECT_EQ(m, -big_integer(UINT64_MAX));
    EXPECT_FALSE(m.to_int64().has_value());
    big_integer two(uint64_t(1) << 63);
    two *= -2;   // a carry: two limbs
    EXPECT_EQ(two, -(big_integer(1) << 64));
    big_integer limbs = (big_integer(1) << 127) + 1;
    limbs *= -1;
    EXPECT_EQ(limbs, -(big_integer(1) << 127) - 1);
}

//----------------------------------------------------------------------------
// 5. rational::parse and big_float::parse of a long decimal
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, ParseOfALongDecimalInTime) {
    // the reduction was a Lehmer gcd of two numbers of the text's length
    size_t n = Optimized ? 1'000'000 : 100'000;
    string text("0." + std::string(n, '7'));
    expected<rational, math::parse_error> r = rational::parse(text);
    ASSERT_TRUE(r.has_value());
    // 7·(10^n - 1)/9 / 10^n is in lowest terms: no 2 and no 5 in 77…7
    EXPECT_EQ(r->denominator(), big_integer(10).pow(int64_t(n)));
    EXPECT_EQ(r->numerator() * 9, (big_integer(10).pow(int64_t(n)) - 1) * 7);
    expected<big_float, math::parse_error> f = big_float::parse(text, 64);
    ASSERT_TRUE(f.has_value());
    EXPECT_EQ(*f, big_float(rational(7, 9), 64));   // 10^-n below 7/9: the same 64 bits
    // as growth, not against the clock (RULES, tests under load):
    // 16 times the digits, about 60 times the time (n^1.5: 7.6 for 4 times,
    // measured 2026-10-14); the Lehmer gcd before was quadratic, 256
    auto sevens = [](size_t k) { return string("0." + std::string(k, '7')); };
    EXPECT_LINEAR(sevens, [](const string& x) { return rational::parse(x).has_value(); },
                  linearity::Options{.n = 5000, .factor = 16, .max_ratio = 140, .max_n = n, .repeats = 3});
    EXPECT_LINEAR(sevens, [](const string& x) { return big_float::parse(x, 64).has_value(); },
                  linearity::Options{.n = 5000, .factor = 16, .max_ratio = 140, .max_n = n, .repeats = 3});
}

TEST(MathAudit_Tests, ParseOfDecimalsAgainstTheGcd) {
    // the factors of 2 and 5 taken out by a shift and by squared powers of
    // five are the gcd's: random decimals, and the powers of 2 and 5 written
    // out (whose fractions reduce the most)
    std::mt19937_64 g(11);
    auto digits = [&](size_t count) {
        std::string s;
        for (size_t i = 0; i < count; ++i) {
            s += char('0' + g() % 10);
        }
        return s;
    };
    auto check = [](const std::string& sign, const std::string& whole, const std::string& fraction, int64_t exponent) {
        std::string text = sign + whole + "." + fraction + "e" + std::to_string(exponent);
        big_integer n = big_integer::parse(string(whole + fraction + "0")).value() / 10;
        if (sign == "-") {
            n = -n;
        }
        int64_t scale = int64_t(fraction.size()) - exponent;
        rational want = scale >= 0 ? rational(n, big_integer(10).pow(scale)) : rational(n * big_integer(10).pow(-scale));
        auto got = rational::parse(string(text));
        ASSERT_TRUE(got.has_value()) << text;
        EXPECT_EQ(got->numerator(), want.numerator()) << text;
        EXPECT_EQ(got->denominator(), want.denominator()) << text;
        for (rounding mode : {rounding::half_even, rounding::down, rounding::up}) {
            auto f = big_float::parse(string(text), 70, mode);
            ASSERT_TRUE(f.has_value()) << text;
            EXPECT_EQ(*f, big_float(want, 70, mode)) << text;
        }
    };
    for (int i : range(3000)) {
        (void)i;
        std::string whole = digits(g() % 25);
        std::string fraction = digits(g() % 25) + std::string(g() % 4 ? 0 : g() % 30, '0');
        if (whole.empty() && fraction.empty()) {
            continue;
        }
        check(g() % 2 ? "-" : "", whole, fraction, int64_t(g() % 81) - 40);
    }
    for (int k : {1, 2, 3, 7, 26, 27, 28, 55, 100, 300}) {
        std::string five = str(big_integer(5).pow(k).to_string());
        std::string two = str(big_integer(2).pow(k).to_string());
        for (int64_t e : {-int64_t(k) - 3, -int64_t(k), -int64_t(k) / 2, int64_t(0), int64_t(5)}) {
            check("", five, "", e);
            check("", "0", "000" + five, e);
            check("-", two, "", e);
            check("", five + "000", "", e);
        }
    }
}

//----------------------------------------------------------------------------
// 6. random: log-gamma without the global signgam
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, PoissonAndBinomialInTwoThreads) {
    // std::lgamma wrote signgam: two threads drawing from their own randoms
    // raced on it (TSan's report; the build without it shows the numbers)
    auto draw = [](uint64_t seed) {
        math::random r(seed);
        uint64_t sum = 0;
        for (int i : range(20000)) {
            (void)i;
            sum += r.next_poisson(50) + r.next_binomial(1000, 0.3) + r.next_poisson(3);
        }
        return sum;
    };
    uint64_t a = 0;
    uint64_t b = 0;
    std::thread first([&] {
        a = draw(1);
    });
    std::thread second([&] {
        b = draw(2);
    });
    first.join();
    second.join();
    EXPECT_EQ(a, draw(1));
    EXPECT_EQ(b, draw(2));
    EXPECT_NE(a, b);
}

//----------------------------------------------------------------------------
// 7. int_rect and int_point at int32_t's ends
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, IntRectExtentsHeldAtInt32Max) {
    // a width of 2^32 - 1 was cut to -1: an empty rectangle from two corners
    auto r = math::int_rect::from_points({INT32_MIN, 0}, {INT32_MAX, 1});
    EXPECT_FALSE(r.is_empty());
    EXPECT_EQ(r, math::int_rect(INT32_MIN, 0, INT32_MAX, 1));
    auto u = math::int_rect(INT32_MIN, 0, 1, 1).united(math::int_rect(INT32_MAX - 1, 0, 1, 1));
    EXPECT_FALSE(u.is_empty());
    EXPECT_EQ(u, math::int_rect(INT32_MIN, 0, INT32_MAX, 1));
    auto tall = math::int_rect::from_points({0, INT32_MAX}, {1, INT32_MIN});
    EXPECT_EQ(tall, math::int_rect(0, INT32_MIN, 1, INT32_MAX));
    // exactly INT32_MAX wide, and one less: as they are
    EXPECT_EQ(math::int_rect::from_points({-1, 0}, {INT32_MAX - 1, 1}).width, INT32_MAX);
    EXPECT_EQ(math::int_rect::from_points({0, 0}, {INT32_MAX - 1, 1}).width, INT32_MAX - 1);
    EXPECT_EQ(math::int_rect::from_points({5, 7}, {1, 2}), math::int_rect(1, 2, 4, 5));
    // inflated past the range: held; shrunk below zero: empty, as before
    EXPECT_EQ(math::int_rect(0, 0, INT32_MAX, 1).inflated(1, 0), math::int_rect(-1, 0, INT32_MAX, 1));
    EXPECT_EQ(math::int_rect(0, 0, 10, 10).inflated(-10, 0), math::int_rect(10, 0, -10, 10));
    EXPECT_TRUE(math::int_rect(0, 0, 10, 10).inflated(-10, 0).is_empty());
    EXPECT_EQ(math::int_rect(0, 0, 1, 1).inflated(INT32_MIN, 0).width, INT32_MIN);
    // the intersection was never past the range
    EXPECT_EQ(r.intersection(u), math::int_rect(INT32_MIN, 0, INT32_MAX, 1));
}

TEST(MathAudit_Tests, IntPointArithmeticWraps) {
    // int32_t's arithmetic, an overflow included (the page's words) — it was
    // a signed overflow, undefined; it now wraps as Go's image.Point does
    EXPECT_EQ(math::int_point(INT32_MAX, 0) + math::int_point(1, 0), math::int_point(INT32_MIN, 0));
    EXPECT_EQ(math::int_point(INT32_MIN, 5) - math::int_point(1, 0), math::int_point(INT32_MAX, 5));
    EXPECT_EQ(-math::int_point(INT32_MIN, 1), math::int_point(INT32_MIN, -1));
    math::int_point p(INT32_MAX, INT32_MIN);
    p += math::int_point(2, 0);
    p -= math::int_point(0, 1);
    EXPECT_EQ(p, math::int_point(INT32_MIN + 1, INT32_MAX));
    EXPECT_EQ(math::int_rect(INT32_MAX, 0, 1, 1).translated(1, 0).x, INT32_MIN);
    EXPECT_EQ(math::int_rect(0, INT32_MIN, 1, 1).translated(0, -1).y, INT32_MAX);
    // undefined behaviour is no constant expression: these are now
    EXPECT_TRUE(constant_call([] {
        return (math::int_point(INT32_MAX, 0) + math::int_point(1, 0)).x;
    }));
    EXPECT_TRUE(constant_call([] {
        return (-math::int_point(INT32_MIN, 0)).x;
    }));
    EXPECT_TRUE(constant_call([] {
        return math::int_rect(0, 0, 1, 1).inflated(INT32_MAX, 0).width;
    }));
    EXPECT_TRUE(constant_call([] {
        return math::int_rect(INT32_MAX, 0, 1, 1).translated(INT32_MAX, 0).x;
    }));
}

//----------------------------------------------------------------------------
// 8. easing::steps at INT32_MAX
//----------------------------------------------------------------------------

TEST(MathAudit_Tests, StepsOfInt32MaxJumpingAtBothEnds) {
    // count + 1 jumps overflowed an int: the clamp's bounds crossed and the
    // middle of the animation read 1
    auto e = math::easing::steps(INT32_MAX, math::step_position::jump_both);
    EXPECT_EQ(e(0.5f), 0.5f);
    EXPECT_EQ(e(0.25f), 0.25f);
    EXPECT_GT(e(0.0f), 0.0f);
    EXPECT_LT(e(0.0f), 1e-9f);
    EXPECT_EQ(e(1.0f), 1.0f);
    // the other positions at INT32_MAX, and jump_none's least count
    EXPECT_EQ(math::easing::steps(INT32_MAX, math::step_position::jump_start)(1.0f), 1.0f);
    EXPECT_EQ(math::easing::steps(INT32_MAX, math::step_position::jump_end)(0.0f), 0.0f);
    EXPECT_EQ(math::easing::steps(INT32_MAX, math::step_position::jump_none)(1.0f), 1.0f);
    EXPECT_EQ(math::easing::steps(1, math::step_position::jump_none)(0.75f), 1.0f);
}
