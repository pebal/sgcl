//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The domain of money's proof at run time (DESIGN 1297, 1298, 1337, part 2):
// the contracts of tests/math/money_contracts.h checked after every call over
// a whole small domain.
//  A. The states: money(), a zero of no currency at scale 2, and every amount
//     of the list below in every currency of the list: none, JPY (0 digits),
//     PLN (2), BHD (3), CLF (4), CHF (cash step 0.05), DKK (0.50), HUF (no
//     cash digits) and QQQ, a code ISO 4217 does not list (2 digits). The
//     amounts hold the boundaries: zeros at scales 0, 2 and 3, a negative
//     zero, one and minus one, halves and ties at each currency's digits,
//     fewer and more digits than a currency has, negative scales, and the
//     edges of int64_t's minor units at 0, 2, 3 and 4 digits, one past them
//     and far past them.
//  B. Every unary member in every state with every argument form: the eight
//     roundings of round, round_cash and div; divisors 0, 1, -1, 2, 3, 7,
//     0.3, -0.5, 0.00001 and NaN and both infinities; factors of the amount
//     list and the three non-finite ones; split into 0, 1, 2, 3, 7, 10 parts;
//     allocate by every list of one to three ratios over {0, 1, 2, 3, 0.5},
//     by the empty list, all zeros, a negative, a NaN and an infinity, both
//     forms; convert into every currency at rates 1, 0.5, 4.123, 1e-9, 0, -1,
//     NaN, infinity with each rounding; format in four locales and three
//     displays; format_value in fields of three widths, each alignment, fills
//     of one to three bytes and the flags that change nothing. split and
//     allocate at their limits (2^20 and 2^20 + 1 parts) in two states.
//  C. Every pair of states through +, -, +=, -=, == and <=>; a state and
//     itself through += and -= (b an alias of *this).
//  D. The constructors: money(amount, c) for every amount and the three
//     non-finite ones in every currency and none; money(minor, c, in_place)
//     at 0, 1, -1, 1250 and int64_t's ends in every currency and none.
//  E. The texts: what to_string writes of every state, the code before the
//     amount, the code in lower case, malformed texts (each form the grammar
//     leaves out), every prefix and suffix of two texts, and the lengths 1022
//     to 1026 around the limit of 1024 bytes with and without a point, in
//     both orders, at 0, 2, 3 and 4 digits; each through parse, money(text)
//     and from_text, read from a heap block of exactly its size; the short
//     texts and the prefixes and suffixes also as views followed in memory by
//     a byte a reader past their end would take for its own.
//  F. Sequences: a copy and then a compound operation on it, the source
//     unchanged; a move by construction and by assignment, a copy
//     assignment, each also into itself; a moved-from money through every
//     unary member and a compound operation.
// Every check is the contract's; the domain adds one (labelled "domain"): an
// exception that no contract's throw clause took. Every documented throw must
// be reached once at least.
#include <tests/math/money_contracts.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace {
    using namespace money_contract;

    struct Report {
        std::map<std::string, std::pair<long, std::string>> what;
        std::set<std::string> reached;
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

    // One call: an exception that went through no throw clause is the domain's finding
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

    checked of(const money& m) {
        checked c;
        c.v = m;
        return c;
    }

    std::string text(const money& m) {
        return text_of(m) + (m.currency() ? "" : " (none, scale " + std::to_string(m.amount().scale()) + ")");
    }

    std::string text(const decimal& d) {
        return std::string(d.to_string().as_string_view()) + "@" + std::to_string(d.scale());
    }

    const char* const mode_name[] = {"half_even", "half_up", "half_down", "up", "down", "ceiling", "floor", "unnecessary"};
    const rounding modes[] = {rounding::half_even, rounding::half_up, rounding::half_down, rounding::up,
                              rounding::down, rounding::ceiling, rounding::floor, rounding::unnecessary};

    vector<txt::currency> currencies() {
        vector<txt::currency> v;
        v.push_back(txt::currency());
        for (const char* code : {"JPY", "PLN", "BHD", "CLF", "CHF", "DKK", "HUF", "QQQ"}) {
            v.push_back(txt::currency(code));
        }
        return v;
    }

    vector<decimal> amounts() {
        constexpr int64_t hi = std::numeric_limits<int64_t>::max(), lo = std::numeric_limits<int64_t>::min();
        vector<decimal> v;
        for (const char* t : {"0", "0.00", "0.000", "-0.00", "1", "-1", "0.5", "-0.5", "1.5", "2.5", "-2.5", "0.01",
                              "-0.01", "0.005", "0.015", "-0.025", "0.0049", "0.0051", "12.505", "-12.505", "12.50",
                              "123.456", "0.001", "-0.001", "1.2345", "-1.23455", "99999.995"}) {
            v.push_back(decimal(string_view(t)));
        }
        v.push_back(decimal(int64_t(5), -2));    // 500 at scale -2
        v.push_back(decimal(int64_t(-15), -1));  // -150 at scale -1
        for (int32_t s : {0, 2, 3, 4}) {
            v.push_back(decimal(hi, s));
            v.push_back(decimal(lo, s));
            v.push_back(decimal(big_integer(hi) + 1, s));
            v.push_back(decimal(big_integer(lo) - 1, s));
        }
        v.push_back(decimal(string_view("1000000000000000000000000000000.5")));
        v.push_back(decimal(string_view("-1000000000000000000000000000000")));
        return v;
    }

    vector<decimal> non_finite() {
        vector<decimal> v;
        v.push_back(decimal::nan());
        v.push_back(decimal::infinity());
        v.push_back(-decimal::infinity());
        return v;
    }

    vector<money> states() {
        vector<money> v;
        v.push_back(money());
        v.push_back(money() * decimal(string_view("1.00")));   // a zero of no currency at scale 2
        const auto cs = currencies();
        const auto as = amounts();
        for (const auto& c : cs) {
            if (!c) {
                continue;
            }
            for (const auto& a : as) {
                v.push_back(money(a, c));
            }
        }
        return v;
    }

    // The fields format_value is given: none; widths below, at and past
    // the text of each state (1, 9 and 40); each alignment; a fill of one,
    // two and three bytes; the sign, '#' and '0', which change nothing
    vector<txt::format_spec> field_specs() {
        vector<txt::format_spec> v;
        v.push_back(txt::format_spec{});
        for (unsigned w : {1u, 9u, 40u}) {
            for (char a : {char(0), '<', '>', '^'}) {
                txt::format_spec s;
                s.width = w;
                s.align = a;
                v.push_back(s);
            }
        }
        for (char32_t fill : {U'*', U'\u00b7', U'\u20ac'}) {
            txt::format_spec s;
            s.width = 17;
            s.align = '^';
            s.fill = fill;
            v.push_back(s);
        }
        txt::format_spec flags;
        flags.width = 12;
        flags.sign = '+';
        flags.alternate = true;
        flags.zero = true;
        v.push_back(flags);
        return v;
    }

    struct Totals {
        long states = 0, unary = 0, pairs = 0, made = 0, texts = 0, sequences = 0;
    };

    // B: every unary member in one state
    void unary(const money& s, Totals& t) {
        const std::string at = text(s);
        const checked c = of(s);
        run(at + ": amount", [&] { (void)c.amount(); });
        run(at + ": currency", [&] { (void)c.currency(); });
        run(at + ": minor_units", [&] { (void)c.minor_units(); });
        run(at + ": zero", [&] { (void)c.zero(); });
        run(at + ": negative", [&] { (void)c.negative(); });
        run(at + ": to_string", [&] { (void)c.to_string(); });
        run(at + ": to_text", [&] { (void)c.to_text(); });
        run(at + ": operator-()", [&] { (void)-c; });
        t.unary += 8;
        for (const auto& spec : field_specs()) {
            run(at + ": format_value", [&] {
                char room[64];
                txt::format_sink out(room, sizeof room);
                format_value(out, c, spec);
            });
            ++t.unary;
        }
        for (int k = 0; k < 8; ++k) {
            run(at + ": round(" + mode_name[k] + ")", [&] { (void)c.round(modes[k]); });
            run(at + ": round_cash(" + mode_name[k] + ")", [&] { (void)c.round_cash(modes[k]); });
            t.unary += 2;
        }
        run(at + ": round()", [&] { (void)c.round(); });
        run(at + ": round_cash()", [&] { (void)c.round_cash(); });
        static const char* const divisors[] = {"0", "1", "-1", "2", "3", "7", "0.3", "-0.5", "0.00001"};
        vector<decimal> by;
        for (const char* d : divisors) {
            by.push_back(decimal(string_view(d)));
        }
        for (const auto& x : non_finite()) {
            by.push_back(x);
        }
        for (const auto& d : by) {
            run(at + ": div(" + text(d) + ")", [&] { (void)c.div(d); });
            for (int k = 0; k < 8; ++k) {
                run(at + ": div(" + text(d) + ", " + mode_name[k] + ")", [&] { (void)c.div(d, modes[k]); });
            }
            t.unary += 9;
        }
        for (const auto& f : amounts()) {
            run(at + ": * " + text(f), [&] { (void)(c * f); });
            ++t.unary;
        }
        for (const auto& f : non_finite()) {
            run(at + ": * " + text(f), [&] { (void)(c * f); });
            ++t.unary;
        }
        for (size_t parts : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(7), size_t(10)}) {
            run(at + ": split(" + std::to_string(parts) + ")", [&] { (void)c.split(parts); });
            ++t.unary;
        }
        // allocate: every list of one to three ratios over {0, 1, 2, 3, 0.5}, and the refused lists
        const decimal r5[] = {decimal(0), decimal(1), decimal(2), decimal(3), decimal(string_view("0.5"))};
        for (int n = 1; n <= 3; ++n) {
            int total = 1;
            for (int i = 0; i < n; ++i) {
                total *= 5;
            }
            for (int code = 0; code < total; ++code) {
                vector<decimal> rs;
                std::string name = "allocate({";
                for (int i = 0, x = code; i < n; ++i, x /= 5) {
                    rs.push_back(r5[x % 5]);
                    name += (i ? " " : "") + text(r5[x % 5]);
                }
                run(at + ": " + name + "})", [&] { (void)c.allocate(span<const decimal>(rs.data(), rs.size())); });
                ++t.unary;
            }
        }
        {
            vector<decimal> none;
            run(at + ": allocate(span {})", [&] { (void)c.allocate(span<const decimal>(none.data(), none.size())); });
            for (const auto& bad : non_finite()) {
                vector<decimal> rs;
                rs.push_back(decimal(1));
                rs.push_back(bad);
                run(at + ": allocate({1 " + text(bad) + "})", [&] { (void)c.allocate(span<const decimal>(rs.data(), rs.size())); });
            }
            t.unary += 4;
        }
        run(at + ": allocate({})", [&] { (void)c.allocate(std::initializer_list<decimal>{}); });
        run(at + ": allocate({1})", [&] { (void)c.allocate({decimal(1)}); });
        run(at + ": allocate({3 7})", [&] { (void)c.allocate({decimal(3), decimal(7)}); });
        run(at + ": allocate({1 1 1})", [&] { (void)c.allocate({decimal(1), decimal(1), decimal(1)}); });
        run(at + ": allocate({0 0})", [&] { (void)c.allocate({decimal(0), decimal(0)}); });
        run(at + ": allocate({1 -1})", [&] { (void)c.allocate({decimal(1), decimal(-1)}); });
        run(at + ": allocate({2 nan})", [&] { (void)c.allocate({decimal(2), decimal::nan()}); });
        t.unary += 7;
        // convert into every currency at every rate, each rounding
        static const char* const rates[] = {"1", "0.5", "4.123", "0.000000001", "0", "-1"};
        vector<decimal> rs;
        for (const char* r : rates) {
            rs.push_back(decimal(string_view(r)));
        }
        rs.push_back(decimal::nan());
        rs.push_back(decimal::infinity());
        for (const auto& to : currencies()) {
            for (const auto& rate : rs) {
                const std::string name = at + ": convert(" + std::string(to.code().as_string_view()) + ", " + text(rate);
                run(name + ")", [&] { (void)convert(c, to, rate); });
                for (int k = 0; k < 8; ++k) {
                    run(name + ", " + mode_name[k] + ")", [&] { (void)convert(c, to, rate, modes[k]); });
                }
                t.unary += 9;
            }
        }
    }

    // format: four locales, three displays (each call formats twice more in its contract)
    void formats(const money& s, Totals& t) {
        const std::string at = text(s);
        const checked c = of(s);
        run(at + ": format()", [&] { (void)c.format(); });
        for (const char* tag : {"en", "pl", "ja", "de-CH"}) {
            const txt::locale l(tag);
            for (auto d : {txt::currency_display::symbol, txt::currency_display::code, txt::currency_display::name}) {
                run(at + ": format(" + tag + ", " + std::to_string(int(d)) + ")", [&] { (void)c.format(l, d); });
                ++t.unary;
            }
        }
    }

    // C: every pair
    void pairs(const vector<money>& ss, Totals& t) {
        for (const auto& a : ss) {
            const checked ca = of(a);
            for (const auto& b : ss) {
                const checked cb = of(b);
                const std::string at = text(a) + " and " + text(b);
                run(at + ": +", [&] { (void)(ca + cb); });
                run(at + ": -", [&] { (void)(ca - cb); });
                run(at + ": +=", [&] {
                    checked x = ca;
                    x += cb;
                });
                run(at + ": -=", [&] {
                    checked x = ca;
                    x -= cb;
                });
                run(at + ": ==", [&] { (void)(ca == cb); });
                run(at + ": <=>", [&] { (void)(ca <=> cb); });
                t.pairs += 6;
            }
            run(text(a) + ": a += a", [&] {
                checked x = ca;
                x += x;
            });
            run(text(a) + ": a -= a", [&] {
                checked x = ca;
                x -= x;
            });
            t.pairs += 2;
        }
    }

    // D: the constructors
    void made(Totals& t) {
        auto as = amounts();
        for (const auto& x : non_finite()) {
            as.push_back(x);
        }
        for (const auto& c : currencies()) {
            const std::string code(c.code().as_string_view());
            for (const auto& a : as) {
                run("money(" + text(a) + ", " + code + ")", [&] { checked m(a, c); });
                ++t.made;
            }
            for (int64_t u : {int64_t(0), int64_t(1), int64_t(-1), int64_t(1250), std::numeric_limits<int64_t>::max(),
                              std::numeric_limits<int64_t>::min()}) {
                run("money(" + std::to_string(u) + ", " + code + ", in_place)", [&] { checked m(u, c, std::in_place); });
                ++t.made;
            }
        }
        run("money()", [&] { checked m; });
        ++t.made;
    }

    // E: one text through parse, money(text) and from_text
    // One text through parse, money(text) and from_text, read as the view it is given
    void read_view(std::string_view v0, Totals& t) {
        const string_view v(v0.data(), v0.size());
        const std::string s(v0);
        const std::string at = "text \"" + (s.size() > 40 ? s.substr(0, 16) + "..." + s.substr(s.size() - 16) : s) + "\" ("
                               + std::to_string(s.size()) + " bytes)";
        run(at + ": parse", [&] { (void)checked::parse(v); });
        run(at + ": money(text)", [&] { checked m(v); });
        run(at + ": from_text", [&] { (void)checked::from_text(v); });
        t.texts += 3;
    }

    // The same, the text copied into a heap block of exactly its size (std::malloc, as the fuzz harnesses' input):
    // a read past the text's end lies outside the block, which an address-sanitizer build reports where the result
    // shows nothing (DESIGN 1337, fix round 1: a std::string's own NUL lay past the view, inside its allocation)
    void read(std::string_view v0, Totals& t) {
        const std::unique_ptr<char, void (*)(void*)> block(static_cast<char*>(std::malloc(v0.size())), &std::free);
        if (!v0.empty() && !block) {
            std::abort();
        }
        std::copy_n(v0.data(), v0.size(), block.get());
        read_view(std::string_view(block.get(), v0.size()), t);
    }

    // The same text as a view of a longer buffer whose next byte is each of those a reader might take for its
    // own (a sign, a digit, a point, a space, a letter): a read past the text's end shows in the result
    void read_before(const std::string& s, Totals& t) {
        read(s, t);
        for (char next : {'-', '5', '.', ' ', 'A'}) {
            const std::string buffer = s + next;
            read_view(std::string_view(buffer.data(), s.size()), t);
        }
    }

    void texts(const vector<money>& ss, Totals& t) {
        for (const auto& s : ss) {
            const std::string w = text_of(s);
            read_before(w, t);
            const size_t sp = w.rfind(' ');
            if (sp != std::string::npos) {
                const std::string amount = w.substr(0, sp), code = w.substr(sp + 1);
                read(code + " " + amount, t);
                std::string lower = code;
                for (auto& ch : lower) {
                    ch = char(ch | 0x20);
                }
                read(amount + " " + lower, t);
            }
        }
        for (const char* m : {"", " ", "PLN", "12.50", "12.50PLN", "12.50  PLN", "PLN  12.50", "+12.50 PLN", "12,50 PLN",
                              "1e5 PLN", "12. PLN", ".5 PLN", "- PLN", "-", "12.50 PL", "12.50 PLNX", "12.50 P1N",
                              "12.50 PLN ", " 12.50 PLN", "PLN 12.50 PLN", "--1 PLN", "1.2.3 PLN", "PLN -0.00", "-0 JPY",
                              "00012.500 BHD", "12.50 \xC5\x81OD", "\t12.50 PLN", "1 234 PLN", "PLN 12.5.0", "-.5 PLN",
                              "PLN", "PLN 1", "1 PLN", "0 QQQ", "qqq 0.5", "12.50 pLn"}) {
            read(m, t);
        }
        read(std::string_view("12.50 PLN\0", 10), t);
        read(std::string_view("12.50\0PLN", 9), t);
        // the codes at the ends of the letters, the bytes beside them, and each check of the form
        for (const char* m : {"1 AUD", "AUD 1", "1 aud", "aud 1", "1 ZAR", "zar 1", "1 AZZ", "azz 1", "1 ZZA",
                              "zza -1.5", "Azz 2", "aZZ 2", "1 @PL", "@PL 1", "1 [PL", "[PL 1", "1 PL`", "`PL 1",
                              "1 P{N", "{PL 1", "1 PL@", "P@N 1", "PL[ 1", "Pz` 1", "PLN ", "PL", "P", "PL1 2",
                              "P1N 2", "PLN\t1", "PLN1", "PLNX 1", "1 PL", "1 PLNX", "1 P1N", "1 PL1", "1 1PL", "1.",
                              "1. PLN", "-1. PLN", "PLN 1.", "PLN -", "PLN -.5", "PLN .5", "PLN 1.5.", "PLN 1-",
                              "1- PLN", "PLN 1 ", "PLN  1", "-", "--", "- ", "1 ", " 1", "1  PLN", "0 PLN", "-0 PLN",
                              "PLN 0.0", "PLN -0.000", "00.5 PLN", "1.05 JPY", "1.5 BHD", "1.23456 CLF",
                              // a code in front with a byte that is no letter and an amount that does not read:
                              // refused at the code, before the amount is read
                              "P1N x", "PL1 x", "P@N -", "Pl[ 1.", "P1N ", "PL1 -"}) {
            read_before(m, t);
        }
        // every prefix and suffix of two texts, each a view into the whole text (the byte after a prefix is the
        // text's next byte)
        for (const std::string w : {std::string("-12.505 PLN"), std::string("PLN -12.505"), std::string("0.5 aZz"),
                                    std::string("ZAR 00.50")}) {
            for (size_t k = 0; k <= w.size(); ++k) {
                read_view(std::string_view(w.data(), k), t);
                read_view(std::string_view(w.data() + k, w.size() - k), t);
            }
        }
        // the limit of 1024 bytes as to_string writes the value, at 0, 2, 3 and 4 digits in both orders: a sign or
        // none, zeros in front of the whole part or none, a whole part of digits or of zeros alone, no point or a
        // fraction of 1, d and d + 1 digits that are fives, zeros, or zeros ending in a five, at 1019 to 1026 bytes
        for (const auto& [code, d] : {std::pair<const char*, size_t>{"JPY", 0}, {"PLN", 2}, {"BHD", 3}, {"CLF", 4}}) {
            for (const char* sign : {"", "-"}) {
                for (size_t zeros : {size_t(0), size_t(1), size_t(3)}) {
                    for (bool whole_zero : {false, true}) {
                        vector<std::string> fractions;
                        fractions.push_back("");
                        for (size_t f : {size_t(1), d, d + 1}) {
                            if (f == 0) {
                                continue;
                            }
                            fractions.push_back("." + std::string(f, '5'));
                            fractions.push_back("." + std::string(f, '0'));
                            fractions.push_back("." + std::string(f - 1, '0') + "5");
                        }
                        for (const auto& fraction : fractions) {
                            for (size_t total = 1019; total <= 1026; ++total) {
                                const size_t used = 4 + std::string_view(sign).size() + fraction.size();
                                if (total <= used + zeros) {
                                    continue;
                                }
                                const size_t rest = total - used - zeros;   // the whole part after its zeros
                                const std::string whole = std::string(zeros, '0') + (whole_zero ? std::string(rest, '0') : "7" + std::string(rest - 1, '3'));
                                const std::string amount = sign + whole + fraction;
                                read(amount + " " + code, t);
                                read(std::string(code) + " " + amount, t);
                            }
                        }
                    }
                }
            }
        }
        // the limit of 1024 bytes: amounts of every length that brings the text to 1022..1026 bytes
        for (const char* code : {"JPY", "PLN", "BHD", "CLF", "QQQ"}) {
            for (size_t total = 1022; total <= 1026; ++total) {
                const size_t n = total - 4;   // the amount's bytes
                const std::string whole(n, '7');
                std::string pointed(n, '1');
                pointed[n - 2] = '.';   // one digit after the point
                std::string pointed2(n, '2');
                pointed2[n - 4] = '.';   // three digits after the point
                std::string negative = whole;
                negative[0] = '-';
                for (const auto& a : {whole, pointed, pointed2, negative}) {
                    read(a + " " + code, t);
                    read(std::string(code) + " " + a, t);
                }
            }
        }
        read(std::string(1025, '1'), t);
        read(std::string(2000, '1') + " PLN", t);
    }

    // F: sequences
    void sequences(const vector<money>& ss, Totals& t) {
        for (size_t i = 0; i < ss.size(); i += 7) {
            const money& a = ss[i];
            const money& b = ss[(i * 13 + 5) % ss.size()];
            const std::string at = "sequence from " + text(a) + " with " + text(b);
            run(at + ": copy, then +=", [&] {
                checked x = of(a);
                checked y = x;
                copied(x.v, y.v, "copy");
                y += of(b);
                check(x.v.amount().identical(a.amount()) && x.v.currency() == a.currency(), "copy", "post: the source unchanged by an operation on the copy");
            });
            run(at + ": copy, then -=", [&] {
                checked x = of(a);
                checked y = x;
                y -= of(b);
                check(x.v.amount().identical(a.amount()) && x.v.currency() == a.currency(), "copy", "post: the source unchanged by an operation on the copy");
            });
            // a move by construction and by assignment, a copy assignment and
            // each into itself (the contracts of the four), then the
            // moved-from money through every unary member and a compound
            // operation on it
            checked from = of(a);
            checked to = std::move(from);
            checked target = of(b);
            target = std::move(to);
            checked copy = of(b);
            copy = target;
            checked& alias = copy;
            copy = alias;
            copy = std::move(alias);
            Totals ignore;
            unary(from.v, ignore);
            unary(to.v, ignore);
            run(at + ": moved-from +=", [&] {
                checked x = of(from.v);
                x += of(b);
            });
            t.sequences += 8 + ignore.unary;
        }
    }

    const char* const every_throw[] = {
        "money(amount, currency): throw: invalid_argument when c is no currency or the amount is not finite",
        "money(minor_units, currency, in_place): throw: invalid_argument when c is no currency",
        "money(text): throw: bad_expected_access<parse_error> with parse's error",
        "parse: post: a text past 1024 bytes refused at byte 1024",
        "parse: post: a value written past 1024 bytes refused at the amount's end",
        "minor_units: throw: domain_error when the amount has more digits than the currency's or more units than int64_t holds",
        "round: throw: domain_error for rounding::unnecessary on an amount not exact at the digits",
        "round_cash: throw: domain_error for rounding::unnecessary on an amount not a whole number of steps",
        "split: throw: invalid_argument for 0 or more than 2^20 parts",
        "split: throw: domain_error for an amount with more digits than the currency's",
        "allocate(span): throw: invalid_argument for 0 or more than 2^20 ratios, one negative or not finite, or all zero",
        "allocate(span): throw: domain_error for an amount with more digits than the currency's",
        "allocate(initializer_list): throw: invalid_argument for 0 or more than 2^20 ratios, one negative or not finite, or all zero",
        "allocate(initializer_list): throw: domain_error for an amount with more digits than the currency's",
        "div: throw: invalid_argument when by is not finite",
        "div: throw: domain_error when by is zero",
        "div: throw: domain_error for rounding::unnecessary on a quotient not exact at the digits",
        "operator*: throw: invalid_argument when b is not finite",
        "operator+: throw: invalid_argument for two currencies",
        "operator-: throw: invalid_argument for two currencies",
        "operator+=: throw: invalid_argument for two currencies, as *this + b",
        "operator-=: throw: invalid_argument for two currencies, as *this + b",
        "convert: throw: invalid_argument for a rate not finite or not above zero, or no currency",
        "convert: throw: domain_error for rounding::unnecessary on a product not exact at the digits",
    };

    void begin() {
        report = Report{};
        on_violation = violated;
        on_reached = took;
    }

    void end(const char* name, const Totals& t, std::chrono::steady_clock::time_point t0, bool all_throws) {
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        on_violation = nullptr;
        on_reached = nullptr;
        std::printf("[ domain   ] %s: states %ld; unary runs %ld, pairs %ld, constructions %ld, texts %ld, sequences %ld;"
                    " runs %ld; throws reached %zu; %.2f s\n",
                    name, t.states, t.unary, t.pairs, t.made, t.texts, t.sequences, report.runs, report.reached.size(), secs);
        std::string listed;
        for (const auto& [what, r] : report.what) {
            listed += "  " + std::to_string(r.first) + "  " + what + "\n      first: " + r.second + "\n";
        }
        EXPECT_TRUE(report.what.empty()) << report.what.size() << " clauses reported:\n" << listed;
        if (all_throws) {
            std::string missing;
            for (const char* w : every_throw) {
                if (!report.reached.count(w)) {
                    missing += std::string("  ") + w + "\n";
                }
            }
            EXPECT_TRUE(missing.empty()) << "documented throws the domain never reached:\n" << missing;
        }
        report = Report{};
    }
}

TEST(MoneyProof, Domain) {
    begin();
    const auto t0 = std::chrono::steady_clock::now();
    Totals t;
    const auto ss = states();
    t.states = long(ss.size());
    for (const auto& s : ss) {
        unary(s, t);
    }
    // format in the states of the currencies whose locales' patterns differ (and none)
    for (const auto& s : ss) {
        if (!s.currency() || s.currency() == txt::currency("PLN") || s.currency() == txt::currency("JPY")
            || s.currency() == txt::currency("BHD") || s.currency() == txt::currency("CHF")) {
            formats(s, t);
        }
    }
    pairs(ss, t);
    made(t);
    texts(ss, t);
    sequences(ss, t);
    end("money", t, t0, true);
}

// split and allocate at their limit of 2^20 parts and one past it, in a state
// whose units divide and one whose do not, and money()
TEST(MoneyProof, DomainAtThePartLimit) {
    begin();
    const auto t0 = std::chrono::steady_clock::now();
    Totals t;
    vector<money> ss;
    ss.push_back(money());
    ss.push_back(money(decimal(string_view("-12.51")), txt::currency("PLN")));
    t.states = long(ss.size());
    for (const auto& s : ss) {
        const checked c = of(s);
        for (size_t parts : {size_t(1) << 20, (size_t(1) << 20) + 1}) {
            run(text(s) + ": split(" + std::to_string(parts) + ")", [&] { (void)c.split(parts); });
            vector<decimal> rs(parts, decimal(1));
            rs[parts / 2] = decimal(3);
            run(text(s) + ": allocate(" + std::to_string(parts) + " ratios)",
                [&] { (void)c.allocate(span<const decimal>(rs.data(), rs.size())); });
            t.unary += 2;
        }
    }
    end("money at the part limit", t, t0, false);
    EXPECT_EQ(t.unary, 8);
}
