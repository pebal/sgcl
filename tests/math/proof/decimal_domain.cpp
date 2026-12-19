//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The domain of decimal's proof at run time (DESIGN 1297, 1298, 1337, 1574,
// part 2): the contracts of tests/math/decimal_contracts.h checked after
// every call over a whole small domain.
//  A. The states: NaN, both infinities, and every unscaled part of the list
//     below at the scales 0, 2, -3 and 19, with the ties and near-ties of
//     the roundings on both signs at their own scales, 0.1, whole values
//     with exactly as many zeros at the end as their scale, and values whose
//     double a second rounding would miss. The unscaled parts
//     hold the edges of the fast forms each way: one digit, 10^18 - 1 and
//     10^18, int64_t's two ends and one past each (the first the big form
//     takes), 10^19, 2^64 - 1 and 2^64, 10^38 - 1 and 10^38, 2^127 - 1,
//     2^127, 2^128 - 1 and 2^128 (the last 128 bits hold and the first they
//     do not), a value of 62 digits, 61 nines (a digit count past 128 bits
//     that the estimate gives exactly) and a value of 121 digits (texts past
//     96 bytes; also at the scales 1 and 121), with 1 at scale 120, and
//     2^61 - 1 (the hash's prime), 10^31, 10^34 and 10^37 (where the digit
//     count's estimate from the bit length comes closest to one too few);
//     values of more than 800 digits (among
//     them a midpoint between two doubles, exact and just above) go through
//     the unary members alone; the precision of 2^4481281, where the digit
//     estimate's margin of 1e-6 is what keeps it from one too many.
//  B. Every unary member in every state with every argument form: rescale to
//     the scale itself, one place either way, 0, -2, 3 and 20; round_precision
//     and sqrt to 0 (refused), 1, 2, 3, 5, 18, 19, 38 and 39 digits; each in
//     the eight roundings; to_big_integer in the eight; the parts, the
//     texts, the conversions; format_value in every type and precision and
//     sign, and fields of each alignment, fill and '0'.
//  C. Every pair of states through +, -, *, %, the four compound
//     assignments, div_rem, ==, <=>, identical, div at scales 0 and 3 and
//     div_precision to 0 (refused), 1, 4, 19, 20, 37 and 38 digits (20 and 37
//     put the 128-bit quotient past 64 bits), each in the eight roundings;
//     a state and itself through the compound assignments (b an alias of
//     *this); equal values hash alike and trim to identical values.
//  D. The scales' edges: values at scale INT32_MAX, INT32_MIN and a million
//     either way, through every member that does not multiply the value out
//     (the comparisons with every state, the parts, to_double, to_int64,
//     to_scientific, sqrt, round_precision, the product with every state,
//     div_precision with every finite state), and rescale, trim_scale and
//     to_big_integer where the scale is positive: the far quotient that is
//     known without its power of ten.
//  E. The constructors: from whole numbers of every width at their ends,
//     from big_integers and unscaled parts with scales, from doubles at
//     their edges (0, -0, the subnormals, the largest, 0.1, 2^53 + 1, NaN,
//     the infinities) and shortest of the same, from fractions to scales in
//     the eight roundings.
//  F. The texts: what to_string and to_scientific write of every state, the
//     grammar's forms and its malformed forms, every case of NaN and the
//     infinities, the exponents at a million and one past either way, 18,
//     19, 38 and 39 digits on either side of the point, every prefix of
//     four texts, words wrong in their first or a later letter, leading
//     zeros before the first digit at a million down; each through parse
//     and decimal(text), read from a heap block of exactly its size and also
//     as a view followed in memory by a byte a reader past its end would
//     take for its own (a digit, a point, an exponent's mark, a sign, a
//     letter).
//  G. Sequences: a copy and then a compound operation on it, the source
//     unchanged; a move by construction and by assignment, a copy
//     assignment, each also into itself; a moved-from decimal through the
//     unary members and a compound operation; a value that left the 64-bit
//     form by a product and came back by a division.
// Every check is the contract's; the domain adds one (labelled "domain"): an
// exception that no contract's throw clause took. Every documented throw must
// be reached once at least, and every path of the class (the 64-bit, the
// 128-bit and the big form of each member that has them) taken once at least:
// the path a call takes is told by the conditions the body branches on,
// computed here from the arguments.
#include <tests/math/decimal_contracts.h>
#include <sgcl/core/vector.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {
    using namespace decimal_contract;

    struct Report {
        std::map<std::string, std::pair<long, std::string>> what;
        std::set<std::string> reached;
        std::map<std::string, long> paths;
        long runs = 0;
        bool taken = false;   // the run's exception went through a throw clause
        std::string current;
        void say(const std::string& s) {
            auto& r = what[s];
            if (r.first++ == 0) {
                r.second = current;
            }
        }
    };
    Report report;

    void violated(const char* member, const char* clause) {
        report.say(std::string(member) + ": " + clause);
    }

    void took(const char* member, const char* clause) {
        report.taken = true;
        report.reached.insert(std::string(member) + ": " + clause);
    }

    void path(const char* p) {
        ++report.paths[p];
    }

    template<class F>
    void run(const std::string& at, F&& f) {
        report.current = at;
        report.taken = false;
        ++report.runs;
        try {
            f();
        } catch (const std::exception& e) {
            if (!report.taken) {
                report.say("domain: an exception no contract's throw clause took (" + std::string(e.what()) + ")");
            }
        }
    }

    checked of(const decimal& d) {
        checked c;
        c.v = d;
        return c;
    }

    std::string show(const decimal& d) {
        if (!d.is_finite()) {
            return special_text(d);
        }
        return digit_text(d.unscaled()).size() > 40 ? "(" + std::to_string(digit_text(d.unscaled()).size()) + " digits)@" + std::to_string(d.scale())
                                                     : (d.sign() < 0 ? "-" : "") + digit_text(d.unscaled()) + "@" + std::to_string(d.scale());
    }

    const char* const mode_name[] = {"half_even", "half_up", "half_down", "up", "down", "ceiling", "floor", "unnecessary"};
    const rounding modes[] = {rounding::half_even, rounding::half_up, rounding::half_down, rounding::up,
                              rounding::down,      rounding::ceiling, rounding::floor,     rounding::unnecessary};

    big_integer big(const char* t) {
        return *big_integer::parse(t);
    }

    bool fits64(const big_integer& u) {
        return u.to_int64().has_value();
    }

    bool fits128(const big_integer& u) {
        return u.abs().bit_length() <= 128;
    }

    // ----- the states

    // 121 digits: a text past ShortText's 96 bytes at every shape
    constexpr const char* long_unscaled = "1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000003";

    const char* const unscaled_parts[] = {
        "0", "1", "-1", "2", "5", "-5", "7", "15", "25", "-25", "125", "1000", "12345", "-99999",
        "999999999999999999", "1000000000000000000", "-1000000000000000000",
        "9223372036854775807", "-9223372036854775808", "9223372036854775808", "-9223372036854775809",
        "10000000000000000000", "18446744073709551615", "18446744073709551616",
        "99999999999999999999999999999999999999", "100000000000000000000000000000000000000",
        "170141183460469231731687303715884105727", "170141183460469231731687303715884105728",
        "340282366920938463463374607431768211455", "-340282366920938463463374607431768211456",
        "10000000000000000000000000000000000000000000000000000000000007",
        // mutation run (DESIGN 1574): past 2^128 a value whose digit estimate is the count itself (61 nines: the
        // estimate's slack is not taken up by the loop), and a text past ShortText's 96 bytes at every shape
        "9999999999999999999999999999999999999999999999999999999999999", long_unscaled,
        // the hash's prime 2^61 - 1, the edge of its reduction
        "2305843009213693951", "-2305843009213693951",
    };

    // the ties and near-ties of the roundings, on both signs, at their scales
    const std::pair<const char*, int> ties[] = {
        {"25", 1}, {"-25", 1}, {"35", 1}, {"-35", 1}, {"15", 1}, {"5", 1}, {"-5", 1}, {"2675", 3}, {"-2665", 3},
        {"2501", 3}, {"-2499", 3}, {"125", 2}, {"-125", 2}, {"999996", 3}, {"0", -2}, {"0", 3}, {"1", 18},
        {"1", -18}, {"1", 38}, {"-9223372036854775808", 18}, {"9223372036854775807", -1},
        {"1", 120}, {long_unscaled, 1}, {long_unscaled, 121},
        // to_int64's table read at the scale itself: 0.1, whole values with exactly scale zeros at the end, and the
        // first negative scale past the table
        {"1", 1}, {"-1", 1}, {"1500", 2}, {"-120", 1}, {"1", -19}, {"-1", -19},
        // an unscaled part more than ten times the 121-digit one, one scale higher: the exact compare at a scale
        // difference of 1 where the value at the higher scale is the larger
        {"20000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000", 1},
        // to_double's one-operation path at its edges: digits past 2^53 whose double is not exact, divided or
        // multiplied once more (a second rounding that differs from the value's own), and the scales 23 and -23
        // just past the exact powers of ten
        {"17514414707169443", 1}, {"13804984579974445", 2}, {"8904935249411181077", 1},
        {"-7600993806055225469", -3}, {"1", 23}, {"-3", -23},
        // the digit count of 128 bits where its estimate from the bit length comes closest to one too few:
        // 10^31, 10^34 and 10^37 (bit lengths 103, 113 and 123; the header part of the mutation run, DESIGN 1574)
        {"10000000000000000000000000000000", 0}, {"-10000000000000000000000000000000000", 0},
        {"10000000000000000000000000000000000000", 0},
    };

    // values of more than 800 digits, taken by the unary members alone: to_double's path that first cuts such a
    // value to 800 digits with a sticky digit (mutation run, DESIGN 1574); 1 + 2^-53, the midpoint between 1 and
    // the next double, written to 820 digits, exactly (to even: 1) and with a 1 in its last place (up)
    sgcl::vector<decimal> long_states() {
        const std::string many = "1" + std::string(810, '0') + "7";
        const std::string midpoint = "100000000000000011102230246251565404236316680908203125" + std::string(766, '0');
        const std::string above = midpoint.substr(0, midpoint.size() - 1) + "1";
        return {decimal(big(many.c_str()), 0), decimal(big(("-" + many).c_str()), 805), decimal(big(many.c_str()), 812),
                decimal(big(("9" + std::string(820, '9')).c_str()), 3), decimal(big(midpoint.c_str()), 819),
                decimal(big(above.c_str()), 819), decimal(big(("-" + above).c_str()), 819)};
    }

    sgcl::vector<decimal> states() {
        sgcl::vector<decimal> out;
        out.push_back(decimal::nan());
        out.push_back(decimal::infinity());
        out.push_back(-decimal::infinity());
        for (const char* u : unscaled_parts) {
            for (int s : {0, 2, -3, 19}) {
                out.push_back(decimal(big(u), s));
            }
        }
        for (const auto& [u, s] : ties) {
            out.push_back(decimal(big(u), s));
        }
        return out;
    }

    // values at the edges of the scale, for the members that do not multiply them out
    sgcl::vector<decimal> edges() {
        return {decimal(1, INT32_MAX), decimal(-7, INT32_MIN), decimal(999, INT32_MIN), decimal(1, 1000000),
                decimal(123, -1000000), decimal(0, INT32_MAX), decimal(0, INT32_MIN),
                decimal(big("340282366920938463463374607431768211457"), INT32_MAX)};
    }

    struct Totals {
        long states = 0, unary = 0, pairs = 0, made = 0, texts = 0, sequences = 0, edges = 0;
    };

    // ----- the paths, by the conditions the bodies branch on

    void sum_path(const decimal& a, const decimal& b) {
        if (!a.is_finite() || !b.is_finite()) {
            path("+-: NaN or an infinity");
        } else if (a.scale() == b.scale()) {
            path("+-: one scale");
        } else if (std::abs(int64_t(a.scale()) - b.scale()) <= 18 && fits64(a.unscaled()) && fits64(b.unscaled())) {
            path("+-: two scales, 128 bits");
        } else {
            path("+-: two scales, big");
        }
    }

    void compare_path(const decimal& a, const decimal& b) {
        if (!a.is_finite() || !b.is_finite() || a.unscaled().sign() != b.unscaled().sign() || a.unscaled().sign() == 0) {
            path("<=>: by rank or sign");
            return;
        }
        if (a.scale() == b.scale()) {
            path("<=>: one scale");
            return;
        }
        const int64_t k = int64_t(a.scale()) - b.scale();
        if (k >= -18 && k <= 18 && fits64(a.unscaled()) && fits64(b.unscaled())) {
            path("<=>: two scales, 128 bits");
            return;
        }
        const double ea = double(a.unscaled().bit_length()) * 0.30102999566398120 - double(a.scale());
        const double eb = double(b.unscaled().bit_length()) * 0.30102999566398120 - double(b.scale());
        path(ea - eb > 2 || eb - ea > 2 ? "<=>: two scales, the lengths" : "<=>: two scales, brought to one");
    }

    // the dividend and divisor round_div gets, and whether round_div_pow10 answers far
    void quotient_path(const char* member, const big_integer& n, const big_integer& d, int64_t k) {
        std::string p = member;
        if (k > 18 && digits_of(n) + 1 < digits_of(d) + k) {
            path((p + ": far, no power made").c_str());
            return;
        }
        const big_integer dd = k > 0 ? d * ten_to(k) : d;
        path((p + (fits64(n) && fits64(dd) ? ": 128 bits" : ": big")).c_str());
    }

    void div_path(const decimal& a, const decimal& b, int32_t scale) {
        if (!a.is_finite() || !b.is_finite() || b.sign() == 0) {
            return;
        }
        const int64_t e = int64_t(scale) - a.scale() + b.scale();
        if (e >= 0) {
            quotient_path("div", a.unscaled() * ten_to(e), b.unscaled(), 0);
        } else {
            quotient_path("div", a.unscaled(), b.unscaled(), -e);
        }
    }

    void div_precision_path(const decimal& a, const decimal& b, int32_t digits) {
        if (digits < 1 || !a.is_finite() || !b.is_finite() || b.sign() == 0 || a.sign() == 0) {
            return;
        }
        path(digits <= 37 && fits128(a.unscaled()) && fits128(b.unscaled()) ? "div_precision: 128 bits" : "div_precision: big");
    }

    void text_path(const decimal& d) {
        if (d.is_finite()) {
            path(fits128(d.unscaled()) ? "decimal_text: 128 bits" : "decimal_text: big");
            const int64_t n = digits_of(d.unscaled());
            path(d.scale() <= 0 ? "to_string: no point" : d.scale() >= n ? "to_string: 0. and zeros" : "to_string: a point inside");
        }
    }

    void digits_path(const decimal& d) {
        path(fits64(d.unscaled()) ? "precision: 64 bits" : fits128(d.unscaled()) ? "precision: 128 bits" : "precision: big");
    }

    void double_path(const decimal& d) {
        if (!d.is_finite() || d.sign() == 0) {
            return;
        }
        const auto v = d.unscaled().to_int64();
        if (v && (*v < 0 ? 0 - uint64_t(*v) : uint64_t(*v)) < (uint64_t(1) << 53) && d.scale() >= -22 && d.scale() <= 22) {
            path("to_double: one operation");
        } else {
            path("to_double: from the exact value");
        }
    }

    void trim_path(const decimal& d) {
        if (d.is_finite() && d.sign() != 0 && d.scale() > 0) {
            path(fits64(d.unscaled()) ? "trim_scale: 64 bits" : "trim_scale: big");
        }
    }

    void parse_path(std::string_view t) {
        size_t digits = 0;
        for (char c : t) {
            if (c == 'e' || c == 'E') {
                break;
            }
            digits += ascii_digit(c);
        }
        if (digits) {
            path(digits <= 18 ? "parse: 64 bits" : digits <= 38 ? "parse: 128 bits" : "parse: big");
        }
    }

    // ----- B: the unary members

    std::vector<txt::format_spec> specs() {
        std::vector<txt::format_spec> out;
        for (char type : {char(0), 'f', 'e'}) {
            for (int precision : {-1, 0, 2, 5}) {
                for (char sign : {char(0), '+', ' '}) {
                    txt::format_spec s;
                    s.type = type;
                    s.precision = precision;
                    s.sign = sign;
                    out.push_back(s);
                }
            }
        }
        for (char align : {char(0), '<', '^', '>'}) {
            for (bool zero : {false, true}) {
                for (char32_t fill : {U' ', U'*', U'é'}) {
                    for (int precision : {-1, 2}) {
                        txt::format_spec s;
                        s.width = 14;
                        s.align = align;
                        s.zero = zero;
                        s.fill = fill;
                        s.precision = precision;
                        s.sign = precision < 0 ? '+' : 0;
                        out.push_back(s);
                    }
                }
            }
        }
        return out;
    }

    void unary(const decimal& d, Totals& t) {
        const checked c = of(d);
        const std::string at = show(d);
        for (int i = 0; i < 8; ++i) {
            const rounding r = modes[i];
            std::vector<int32_t> scales{0, -2, 3, 20};
            if (d.is_finite()) {
                scales.push_back(d.scale());
                scales.push_back(d.scale() - 1);
                scales.push_back(d.scale() + 1);
            }
            for (int32_t s : scales) {
                run(at + ": rescale(" + std::to_string(s) + ", " + mode_name[i] + ")", [&] {
                    if (d.is_finite()) {
                        if (s > d.scale()) {
                            path("rescale: up, exact");
                        } else if (s < d.scale()) {
                            quotient_path("rescale", d.unscaled(), big_integer(1), int64_t(d.scale()) - s);
                        }
                    }
                    (void)c.rescale(s, r);
                });
                ++t.unary;
            }
            for (int32_t n : {0, 1, 2, 3, 5, 18, 19, 38, 39}) {
                run(at + ": round_precision(" + std::to_string(n) + ", " + mode_name[i] + ")", [&] { (void)c.round_precision(n, r); });
                run(at + ": sqrt(" + std::to_string(n) + ", " + mode_name[i] + ")", [&] { (void)c.sqrt(n, r); });
                t.unary += 2;
            }
            run(at + ": to_big_integer(" + std::string(mode_name[i]) + ")", [&] { (void)c.to_big_integer(r); });
            ++t.unary;
        }
        run(at + ": the parts", [&] {
            (void)c.unscaled();
            (void)c.scale();
            (void)c.precision();
            (void)c.sign();
            (void)c.is_nan();
            (void)c.is_infinite();
            (void)c.is_finite();
            (void)c.abs();
            (void)-c;
            digits_path(d);
        });
        run(at + ": trim_scale", [&] {
            trim_path(d);
            (void)c.trim_scale();
        });
        run(at + ": to_string", [&] {
            text_path(d);
            (void)c.to_string();
        });
        run(at + ": to_scientific", [&] { (void)c.to_scientific(); });
        run(at + ": to_double", [&] {
            double_path(d);
            (void)c.to_double();
        });
        run(at + ": to_int64", [&] { (void)c.to_int64(); });
        run(at + ": to_rational", [&] { (void)c.to_rational(); });
        run(at + ": operator<<", [&] {
            std::ostringstream os;
            os << c;
        });
        t.unary += 9;
        for (const auto& s : specs()) {
            run(at + ": format_value(type " + std::to_string(int(s.type)) + ", precision " + std::to_string(s.precision) + ", width " +
                    std::to_string(s.width) + ", align " + std::to_string(int(s.align)) + ", zero " + std::to_string(s.zero) + ")",
                [&] {
                    char none = 0;
                    txt::format_sink out(&none, 0);
                    format_value(out, c, s);
                });
            ++t.unary;
        }
    }

    // ----- C: the pairs

    void pair_of(const decimal& a, const decimal& b, Totals& t) {
        const checked x = of(a);
        const checked y = of(b);
        const std::string at = show(a) + " , " + show(b);
        run(at + ": +", [&] {
            sum_path(a, b);
            (void)(x + y);
        });
        run(at + ": -", [&] { (void)(x - y); });
        run(at + ": *", [&] { (void)(x * y); });
        run(at + ": %", [&] { (void)(x % y); });
        run(at + ": div_rem", [&] { (void)x.div_rem(y); });
        run(at + ": ==, <=>, identical", [&] {
            compare_path(a, b);
            const bool eq = x == y;
            (void)(x <=> y);
            (void)x.identical(y);
            if (eq && a.is_finite()) {
                check(a.trim_scale().identical(b.trim_scale()), "trim_scale", "post: equal values give identical results");
            }
        });
        for (char op : {'+', '-', '*', '%'}) {
            run(at + ": compound " + std::string(1, op), [&] {
                checked z = x;
                if (op == '+') {
                    z += y;
                } else if (op == '-') {
                    z -= y;
                } else if (op == '*') {
                    z *= y;
                } else {
                    z %= y;
                }
            });
        }
        t.pairs += 10;
        for (int i = 0; i < 8; ++i) {
            for (int32_t s : {0, 3}) {
                run(at + ": div(" + std::to_string(s) + ", " + mode_name[i] + ")", [&] {
                    div_path(a, b, s);
                    (void)x.div(y, s, modes[i]);
                });
                ++t.pairs;
            }
            for (int32_t n : {0, 1, 4, 19, 20, 37, 38}) {
                run(at + ": div_precision(" + std::to_string(n) + ", " + mode_name[i] + ")", [&] {
                    div_precision_path(a, b, n);
                    (void)x.div_precision(y, n, modes[i]);
                });
                ++t.pairs;
            }
        }
    }

    void pairs(const sgcl::vector<decimal>& ss, Totals& t) {
        for (const auto& a : ss) {
            for (const auto& b : ss) {
                pair_of(a, b, t);
            }
            // b an alias of *this
            for (char op : {'+', '-', '*', '%'}) {
                run(show(a) + ": compound " + std::string(1, op) + " with itself", [&] {
                    checked z = of(a);
                    if (op == '+') {
                        z += z;
                    } else if (op == '-') {
                        z -= z;
                    } else if (op == '*') {
                        z *= z;
                    } else {
                        z %= z;
                    }
                });
                ++t.pairs;
            }
        }
    }

    // ----- D: the scales' edges

    void at_the_edges(const sgcl::vector<decimal>& ss, Totals& t) {
        for (const auto& e : edges()) {
            const checked c = of(e);
            const std::string at = show(e);
            run(at + ": the parts", [&] {
                (void)c.unscaled();
                (void)c.scale();
                (void)c.precision();
                (void)c.sign();
                (void)c.is_finite();
                (void)c.abs();
                (void)-c;
                (void)c.to_scientific();
                double_path(e);
                (void)c.to_double();
                (void)c.to_int64();
            });
            if (e.scale() >= -1000000 && e.scale() <= 1000000) {
                run(at + ": to_string", [&] { (void)c.to_string(); });
            }
            if (e.scale() > 0 || e.sign() == 0) {
                run(at + ": trim_scale", [&] { (void)c.trim_scale(); });
            }
            for (int i = 0; i < 8; ++i) {
                if (e.scale() > 0) {
                    run(at + ": rescale(0, " + std::string(mode_name[i]) + ")", [&] {
                        quotient_path("rescale", e.unscaled(), big_integer(1), e.scale());
                        (void)c.rescale(0, modes[i]);
                    });
                    run(at + ": to_big_integer(" + std::string(mode_name[i]) + ")", [&] { (void)c.to_big_integer(modes[i]); });
                }
                for (int32_t n : {1, 2, 3}) {
                    run(at + ": round_precision(" + std::to_string(n) + ", " + mode_name[i] + ")", [&] { (void)c.round_precision(n, modes[i]); });
                    run(at + ": sqrt(" + std::to_string(n) + ", " + mode_name[i] + ")", [&] { (void)c.sqrt(n, modes[i]); });
                }
            }
            for (const auto& s : ss) {
                const checked o = of(s);
                run(at + " , " + show(s) + ": comparisons, product, div_precision", [&] {
                    compare_path(e, s);
                    compare_path(s, e);
                    (void)(c == o);
                    (void)(c <=> o);
                    (void)(o <=> c);
                    (void)c.identical(o);
                });
                run(at + " * " + show(s), [&] { (void)(c * o); });
                run(show(s) + " * " + at, [&] { (void)(o * c); });
                run(at + " *= " + show(s), [&] {
                    checked z = c;
                    z *= o;
                });
                for (int32_t n : {1, 3}) {
                    run(at + " div_precision " + show(s) + " (" + std::to_string(n) + ")", [&] {
                        div_precision_path(e, s, n);
                        (void)c.div_precision(o, n);
                    });
                    run(show(s) + " div_precision " + at + " (" + std::to_string(n) + ")", [&] { (void)o.div_precision(c, n); });
                }
                t.edges += 9;
            }
            for (const auto& f : edges()) {
                const checked o = of(f);
                run(at + " , " + show(f) + ": comparisons", [&] {
                    compare_path(e, f);
                    (void)(c == o);
                    (void)(c <=> o);
                    (void)c.identical(o);
                    (void)(c * o);
                });
                ++t.edges;
            }
        }
    }

    // ----- E: the constructors

    void made(const sgcl::vector<decimal>& ss, Totals& t) {
        run("decimal()", [] { checked c; (void)c; });
        run("whole numbers at their ends", [] {
            checked a(int8_t(-128)), b(int8_t(127)), c(uint8_t(255)), d(int16_t(-32768)), e(uint16_t(65535));
            checked f(INT32_MIN), g(INT32_MAX), h(uint32_t(UINT32_MAX)), i(INT64_MIN), j(INT64_MAX), k(UINT64_MAX), l(0), n(-1);
            checked o(uint64_t(INT64_MAX) + 1), p(char('a')), q(INT64_MIN, 3), r(UINT64_MAX, -7), s(0, INT32_MIN), u(7, INT32_MAX);
        });
        t.made += 2;
        for (const auto& d : ss) {
            if (d.is_finite()) {
                run(show(d) + ": decimal(big_integer), decimal(big_integer, scale)", [&] {
                    checked a(d.unscaled());
                    checked b(d.unscaled(), d.scale());
                    checked c(d.unscaled(), INT32_MIN);
                    checked e(d.unscaled(), INT32_MAX);
                });
                ++t.made;
            }
        }
        const double doubles[] = {0.0, -0.0, 1.0, -1.0, 0.1, -0.1, 2.5, 1e16, 1e22, 1e23, 9007199254740993.0, 0.3,
                                  std::numeric_limits<double>::min(), std::numeric_limits<double>::denorm_min(),
                                  -std::numeric_limits<double>::denorm_min(), std::numeric_limits<double>::max(),
                                  -std::numeric_limits<double>::max(), 123456.789, 5e-324, 1.7976931348623157e308, 4.35,
                                  std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                                  -std::numeric_limits<double>::infinity()};
        for (double x : doubles) {
            run("decimal(double " + std::to_string(x) + ")", [&] {
                checked c(x);
                (void)c.to_double();
                (void)checked::shortest(x);
            });
            ++t.made;
        }
        // shortest's results read back through to_double, the round trip of the page
        for (const auto& d : ss) {
            if (d.is_finite() && digits_of(d.unscaled()) <= 40) {
                run(show(d) + ": shortest(to_double())", [&] { (void)checked::shortest(d.to_double()); });
                ++t.made;
            }
        }
        run("nan(), infinity()", [] {
            (void)checked::nan();
            (void)checked::infinity();
            check(hash_of(decimal::nan()) != hash_of(decimal::infinity()) && hash_of(decimal::nan()) != hash_of(-decimal::infinity()) &&
                      hash_of(decimal::infinity()) != hash_of(-decimal::infinity()),
                  "std::hash", "post: NaN, +Infinity and -Infinity have hashes of their own");
        });
        const std::pair<const char*, const char*> fractions[] = {
            {"2", "3"}, {"-2", "3"}, {"1", "2"}, {"-1", "2"}, {"5", "2"}, {"-5", "2"}, {"1", "8"}, {"0", "1"}, {"7", "1"},
            {"1", "3000000000000000000000"}, {"123456789012345678901234567890", "7"}, {"-1", "10000000000000000000000000000000000000000"},
        };
        for (const auto& [n, d] : fractions) {
            const rational q(big(n), big(d));
            for (int32_t s : {0, 1, 2, 4, 20, 40, -1, -3, -25, INT32_MIN}) {
                for (int i = 0; i < 8; ++i) {
                    run(std::string(n) + "/" + d + " to " + std::to_string(s) + " " + mode_name[i], [&] {
                        if (s < 0) {
                            quotient_path("decimal(rational)", q.numerator(), q.denominator(), -int64_t(s));
                        }
                        checked c(q, s, modes[i]);
                    });
                    ++t.made;
                }
            }
        }
    }

    // ----- F: the texts

    // A text read from a heap block of exactly its size, and as a view followed in memory by a byte a reader past
    // its end would take for its own: a digit, a point, an exponent's mark, a sign, a letter
    void read(const std::string& text, Totals& t) {
        const size_t n = text.size();
        char* exact = static_cast<char*>(std::malloc(n ? n : 1));
        char* longer = static_cast<char*>(std::malloc(n + 1));
        if (n) {
            std::memcpy(exact, text.data(), n);
            std::memcpy(longer, text.data(), n);
        }
        auto one = [&](const char* p) {
            const string_view view(p, n);
            run("parse \"" + (n > 60 ? text.substr(0, 60) + "..." : text) + "\"", [&] {
                parse_path(text);
                (void)checked::parse(view);
            });
            run("decimal(\"" + (n > 60 ? text.substr(0, 60) + "..." : text) + "\")", [&] { checked c(view); });
            t.texts += 2;
        };
        one(exact);
        for (char after : {'5', '.', 'e', '+', 'n'}) {
            longer[n] = after;
            one(longer);
        }
        std::free(exact);
        std::free(longer);
    }

    std::vector<std::string> texts(const sgcl::vector<decimal>& ss) {
        std::vector<std::string> out = {
            "", "0", "-0", "+0", "00012.3400", "-12.50", ".5", "7.", "1.5e3", "-0.0012E-4", "1e+5", "1E-5", "+.5e-0",
            "NaN", "nan", "NAN", "nAn", "+NaN", "-NaN", "Inf", "inf", "+inf", "-INF", "Infinity", "-infinity",
            "+INFINITY", "infinit", "infinityy", "na", "x", "-x", "+", "-", ".", "-.", "e5", ".e5", "1e", "1e+", "1e-",
            "1ex", "1e5x", "1.2.3", "1 ", " 1", "1_000", "1,5", "0x10", "1/2", "--1", "+-1", "1e--5", "5.e", "1..",
            "1e1000000", "1e1000001", "1e-1000000", "1e-1000001", "12345e999997", "12345e999996", "0e1000001",
            "0e-1000001", "0.000e-999997", "1e99999999999999999999", "1e-99999999999999999999",
            "123456789012345678", "1234567890123456789", "12345678901234567890123456789012345678",
            "123456789012345678901234567890123456789", "12345678901234567.8", "1234567890123456789.0",
            "-0.12345678901234567890123456789012345678", "9223372036854775807", "-9223372036854775808",
            "9223372036854775808", "340282366920938463463374607431768211455", "340282366920938463463374607431768211456",
            "00000000000000000000000000000000000000000000001", ".000000000000000000000000000000000000000000000",
            "1e2147483647", "1e-2147483648",
            // a word whose first letter or whose later letters are wrong; leading zeros before two digits at the
            // first digit's place a million down (mutation run, DESIGN 1574)
            "xan", "-xnf", "xnfinity", "nab", "-ink", "infinitx", "0.000012e-999995", "0.0000012e-999995",
            "-0.000012e-999995",
        };
        // the exponent's place at a million with long digit runs: the limit is on the first digit's place
        out.push_back(std::string(30, '9') + "e999971");
        out.push_back(std::string(30, '9') + "e999972");
        out.push_back("0." + std::string(999999, '0') + "1");
        out.push_back("0." + std::string(1000000, '0') + "1");
        for (const std::string base : {"-12.50e+3", "Infinity", "1.5E-7", "NaN"}) {
            for (size_t k = 0; k <= base.size(); ++k) {
                out.push_back(base.substr(0, k));
            }
        }
        for (const auto& d : ss) {
            out.push_back(text_of(d));
            if (d.is_finite()) {
                out.push_back(scientific_of(d.unscaled(), d.scale()));
            }
        }
        return out;
    }

    // ----- G: sequences

    void sequences(const sgcl::vector<decimal>& ss, Totals& t) {
        for (const auto& d : ss) {
            const std::string at = show(d);
            run(at + ": a copy, then += on it", [&] {
                checked a = of(d);
                checked b(a);
                b += of(decimal(1));
                check(a.v.identical(d) && a.v.is_nan() == d.is_nan(), "sequence", "post: the source of a copy unchanged by an operation on the copy");
            });
            run(at + ": a move by construction, the moved-from used", [&] {
                checked a = of(d);
                checked b(std::move(a));
                (void)a.to_string();
                (void)a.sqrt(3);
                (void)a.rescale(2);
                a += of(decimal(5));
                a *= of(d);
            });
            run(at + ": a move by assignment, a copy assignment, each into itself", [&] {
                checked a = of(d);
                checked b;
                b = std::move(a);
                checked& self = b;
                b = std::move(self);
                const checked& same_one = b;
                b = same_one;
                a = b;
                (void)a.trim_scale();
            });
            t.sequences += 3;
        }
        // a value that left the 64-bit form by a product and came back by a division
        run("out of int64_t and back", [&] {
            checked a(big("9223372036854775807"), 0);
            checked b = of(a * a);
            checked c = of(b.div(a, 0, rounding::unnecessary));
            check(c.v == a.v && in_word(c.v.unscaled()), "sequence", "post: a value back within 64 bits lives in the word again");
            checked d = of(b - b);
            (void)d.precision();
        });
        t.sequences += 1;
    }

    const char* const every_throw[] = {
        "decimal(rational, scale, mode): throw: domain_error for rounding::unnecessary when the fraction does not end within the places",
        "decimal(text): throw: bad_expected_access<parse_error> with parse's error",
        "operator*: throw: length_error when the sum of the scales is past int32_t",
        "operator%: throw: domain_error when b is zero",
        "operator*=: throw: length_error as operator*, *this as it was",
        "operator%=: throw: domain_error as operator%, *this as it was",
        "div: throw: domain_error when by is zero",
        "div: throw: domain_error for rounding::unnecessary when the quotient does not end within scale places",
        "div_precision: throw: domain_error when digits is below 1",
        "div_precision: throw: domain_error when by is zero",
        "div_precision: throw: domain_error for rounding::unnecessary on a quotient of more digits",
        "div_precision: throw: length_error when the scale of the quotient is past int32_t",
        "div_rem: throw: domain_error when by is zero",
        "rescale: throw: domain_error for rounding::unnecessary when a dropped digit is not zero",
        "round_precision: throw: domain_error when digits is below 1",
        "round_precision: throw: domain_error for rounding::unnecessary when a dropped digit is not zero",
        "round_precision: throw: length_error when the scale of the result is past int32_t",
        "sqrt: throw: domain_error when digits is below 1",
        "sqrt: throw: domain_error when the value is below zero",
        "sqrt: throw: domain_error for rounding::unnecessary on a root of more digits",
        "to_big_integer: throw: domain_error for NaN and the infinities",
        "to_big_integer: throw: domain_error for rounding::unnecessary on a value not whole",
        "to_rational: throw: domain_error for NaN and the infinities",
        "parse: empty text",
        "parse: no digits after the sign",
        "parse: not a digit in base 10",
        "parse: an exponent past a million",
    };

    const char* const every_path[] = {
        "+-: NaN or an infinity", "+-: one scale", "+-: two scales, 128 bits", "+-: two scales, big",
        "<=>: by rank or sign", "<=>: one scale", "<=>: two scales, 128 bits", "<=>: two scales, the lengths",
        "<=>: two scales, brought to one", "div: 128 bits", "div: big", "div: far, no power made",
        "rescale: up, exact", "rescale: 128 bits", "rescale: big", "rescale: far, no power made",
        "decimal(rational): 128 bits", "decimal(rational): big", "decimal(rational): far, no power made",
        "div_precision: 128 bits", "div_precision: big", "decimal_text: 128 bits", "decimal_text: big",
        "to_string: no point", "to_string: 0. and zeros", "to_string: a point inside", "precision: 64 bits",
        "precision: 128 bits", "precision: big", "to_double: one operation", "to_double: from the exact value",
        "trim_scale: 64 bits", "trim_scale: big", "parse: 64 bits", "parse: 128 bits", "parse: big",
    };
}

TEST(DecimalProof, Domain) {
    report = Report{};
    on_violation = violated;
    on_reached = took;
    const auto t0 = std::chrono::steady_clock::now();
    Totals t;
    const auto ss = states();
    t.states = long(ss.size());
    for (const auto& s : ss) {
        unary(s, t);
    }
    for (const auto& s : long_states()) {
        unary(s, t);
    }
    // the digit estimate's margin: 2^4481281, whose bit length less one times log10 2 lies 9.2e-7 below a whole
    // number, the first length past 128 bits so close below (mutation run, DESIGN 1574): its precision alone
    run("precision of 2^4481281", [] { (void)of(decimal(big_integer(1) << 4481281, 0)).precision(); });
    pairs(ss, t);
    at_the_edges(ss, t);
    made(ss, t);
    for (const auto& text : texts(ss)) {
        read(text, t);
    }
    sequences(ss, t);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    on_violation = nullptr;
    on_reached = nullptr;
    std::printf("[ domain   ] decimal: states %ld; unary runs %ld, pairs %ld, edges %ld, constructions %ld, texts %ld, sequences %ld;"
                " runs %ld; throws reached %zu; paths %zu; %.2f s\n",
                t.states, t.unary, t.pairs, t.edges, t.made, t.texts, t.sequences, report.runs, report.reached.size(),
                report.paths.size(), secs);
    for (const auto& [p, n] : report.paths) {
        std::printf("[ path     ] %s: %ld\n", p.c_str(), n);
    }
    std::string listed;
    for (const auto& [what, r] : report.what) {
        listed += "  " + std::to_string(r.first) + "  " + what + "\n      first: " + r.second + "\n";
    }
    EXPECT_TRUE(report.what.empty()) << report.what.size() << " clauses reported:\n" << listed;
    std::string missing;
    for (const char* w : every_throw) {
        if (!report.reached.count(w)) {
            missing += std::string("  ") + w + "\n";
        }
    }
    EXPECT_TRUE(missing.empty()) << "documented throws the domain never reached:\n" << missing;
    std::string untaken;
    for (const char* p : every_path) {
        if (!report.paths.count(p)) {
            untaken += std::string("  ") + p + "\n";
        }
    }
    EXPECT_TRUE(untaken.empty()) << "paths the domain never took:\n" << untaken;
    report = Report{};
}
