//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/spell.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/plural.h>
#include <sgcl/txt/spell.h>
#include <sgcl/txt/spell/detail/registry.h>
#include <src/core/detail/stack_guard.h>
#include <src/txt/detail/string_out.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail::spell {
        namespace {
            // The lowest frame address at which a level may still go
            // deeper: the thread's floor and the library's reserve; 1 where
            // the thread's bounds are unknown or the frame lies outside
            // them. Out of line: the thread's words read once a speller
            SGCL_NOINLINE uintptr_t net_floor() noexcept {
                const size_t left = sgcl::detail::stack_left();
                return left == SIZE_MAX ? 1 : sgcl::detail::stack_here() - left + sgcl::detail::StackReserve;
            }

            // The net (DESIGN 1625): whether a level below the outermost
            // one (whose frames are the call's own) has the stack left under
            // the library's reserve, as stack_low() answers
            SGCL_INLINE_HOT bool below_net(uintptr_t& floor, int depth) noexcept {
                if (depth == 0) {
                    return false;
                }
                if (!floor) [[unlikely]] {
                    floor = net_floor();
                }
                return sgcl::detail::stack_here() < floor;
            }
        }

        int64_t power(int64_t radix, int exponent) noexcept {
            int64_t v = 1;
            for (int i = 0; i < exponent; ++i) {
                v *= radix;
            }
            return v;
        }

        void read_set(Rules& out, std::string_view text) {
            size_t cut = text.find('\x1f');
            if (cut == std::string_view::npos) {
                return;
            }
            std::string_view name = text.substr(0, cut);
            if (out.find(name)) {
                return;   // the child's own rule set hides its parent's
            }
            auto set = std::make_unique<RuleSet>();
            set->name = name;
            std::string_view rest = text.substr(cut + 1);
            while (!rest.empty()) {
                size_t end = rest.find('\x1e');
                std::string_view one = rest.substr(0, end);
                rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
                size_t mid = one.find('\x1d');
                if (mid == std::string_view::npos) {
                    continue;
                }
                std::string_view value = one.substr(0, mid);
                Rule r;
                r.text = one.substr(mid + 1);
                if (value == "-x") {
                    set->negative_rule = r;
                    set->negative = &set->negative_rule;
                } else if (value == "x.x" || value == "x,x") {
                    if (!set->improper || value == "x.x") {
                        set->improper_rule = r;
                        set->improper = &set->improper_rule;
                    }
                } else if (value == "0.x") {
                    set->proper_rule = r;
                    set->proper = &set->proper_rule;
                } else if (value == "Inf") {
                    set->infinity_rule = r;
                    set->infinity = &set->infinity_rule;
                } else if (value == "NaN") {
                    set->nan_rule = r;
                    set->nan = &set->nan_rule;
                } else {
                    int64_t base = 0;
                    int64_t radix = 10;
                    size_t slash = value.find('/');
                    std::from_chars(value.data(), value.data() + (slash == std::string_view::npos ? value.size() : slash), base);
                    if (slash != std::string_view::npos) {
                        std::from_chars(value.data() + slash + 1, value.data() + value.size(), radix);
                    }
                    r.base = base;
                    int exponent = 0;
                    if (base > 0 && radix > 1) {
                        int64_t v = radix;
                        while (v <= base) {
                            ++exponent;
                            if (v > INT64_MAX / radix) {
                                break;
                            }
                            v *= radix;
                        }
                    }
                    r.divisor = power(radix, exponent);
                    set->rules.push_back(r);
                }
            }
            out.sets.push_back(std::move(set));
        }

        const Table* table_for(const locale& l) {
            auto key_of = [](const locale& x) {
                std::string k(std::string_view(x.language()));
                std::string s(std::string_view(x.script())), g(std::string_view(x.region()));
                if (!s.empty()) {
                    k += "_" + s;
                }
                if (!g.empty()) {
                    k += "_" + g;
                }
                return k;
            };
            const Table* t = nullptr;
            for (const locale& start : {l, l.maximize()}) {
                for (locale x = start; !t; x = x.parent()) {
                    std::string k = key_of(x);
                    if (k.empty() || k == "und") {
                        break;
                    }
                    t = table_of(k);
                    if (x.language().empty()) {
                        break;
                    }
                    if (std::string(std::string_view(x.to_string())) == std::string(std::string_view(x.parent().to_string()))) {
                        break;
                    }
                }
                if (t) {
                    break;
                }
            }
            return t;
        }

        const Rules* rules_of(const locale& l) {
            struct Seen {
                uint64_t key;
                const Rules* rules;
            };
            constexpr unsigned Recent = 8;
            thread_local Seen recent[Recent];
            thread_local unsigned used = 0, next = 0;
            uint64_t key = cldr::LocaleAccess::key(l);
            for (unsigned i = 0; i < used; ++i) {
                if (recent[i].key == key) {
                    return recent[i].rules;
                }
            }
            const Rules* found = nullptr;
            if (const Table* t = table_for(l)) {
                auto& cache = rules_store();
                for (const auto& r : cache) {
                    if (r->table == t) {
                        found = r.get();
                        break;
                    }
                }
                if (!found) {
                    auto r = std::make_unique<Rules>();
                    r->table = t;
                    for (const Table* f = t; f; f = f->parent ? table_of(f->parent) : nullptr) {
                        for (uint32_t k = 1; k <= f->count; ++k) {
                            read_set(*r, f->texts[k]);
                        }
                    }
                    cache.push_back(std::move(r));
                    found = cache.back().get();
                }
            }
            recent[next] = Seen{key, found};
            next = (next + 1) % Recent;
            used += used < Recent;
            return found;
        }

        void Speller::integer(const RuleSet& set, int64_t n, StringOut& out, int depth) {
            // a loop in the rules: digits, not a hang; and so where the stack
            // the thread has left is under the library's reserve (the net,
            // below_net)
            if (depth > 64 || below_net(_floor, depth)) [[unlikely]] {
                out += std::to_string(n);
                return;
            }
            if (n < 0) {
                if (set.negative) {
                    // the negative rule's substitutions are the number without its sign
                    uint64_t a = uint64_t(0) - uint64_t(n);
                    Rule whole = *set.negative;
                    whole.divisor = INT64_MAX;
                    apply(set, whole, a > uint64_t(INT64_MAX) ? INT64_MAX : int64_t(a), out, depth, 0.0, false);
                    return;
                }
                // no rule of its own: the rule of the magnitude, and a rule that
                // only passes the number on (=%other=) passes it with its sign
                int64_t a = n == INT64_MIN ? INT64_MAX : -n;
                const Rule* by = normal(set, a);
                if (by && passes_on(*by)) {
                    apply(set, *by, n, out, depth, 0.0, false);
                    return;
                }
                out += '-';
                n = a;
            }
            const Rule* rule = normal(set, n);
            if (!rule) {
                out += std::to_string(n);
                return;
            }
            apply(set, *rule, n, out, depth, 0.0, false);
        }

        void Speller::real(const RuleSet& set, double x, StringOut& out, int depth) {
            if (depth > 64 || below_net(_floor, depth)) [[unlikely]] {
                // a loop in the rules (two sets that pass a negative to
                // each other): digits, not the end of the stack; and so
                // where the stack left is under the library's reserve (the
                // net, as in integer)
                out += number_format(_l).format(x).as_string_view();
                return;
            }
            if (std::isnan(x)) {
                if (set.nan) {
                    out.append(set.nan->text);
                } else {
                    out += "NaN";
                }
                return;
            }
            if (std::isinf(x) && x > 0) {
                if (set.infinity) {
                    out.append(set.infinity->text);
                } else {
                    out += "∞";
                }
                return;
            }
            if (x < 0 || (x == 0 && std::signbit(x))) {
                if (set.negative && x < 0) {
                    // the negative rule with the number without its sign in its place
                    _negative = -x;
                    Rule whole = *set.negative;
                    whole.divisor = INT64_MAX;
                    apply(set, whole, 0, out, depth, 0.0, false, true);
                    return;
                }
                if (x < 0) {
                    double whole = std::floor(-x);
                    const Rule* by = whole == -x && whole < 9.2e18 ? normal(set, int64_t(whole))
                                                                  : (-x < 1 && set.proper) ? set.proper : set.improper;
                    if (by && passes_on(*by)) {
                        const RuleSet* named = nullptr;
                        std::string_view t = by->text;
                        size_t open = t.find('='), close = t.find('=', open + 1);
                        std::string_view what = t.substr(open + 1, close - open - 1);
                        if (!what.empty() && what[0] == '%') {
                            named = _r.find(what);
                        }
                        if (named && named != &set) {
                            out.append(t.substr(0, open));
                            // rules-lint: ok 65 levels: depth compared at real's entry (a loop of the rules ends there in digits); the rules are the library's (CLDR's)
                            real(*named, x, out, depth + 1);
                            out.append(t.substr(close + 1));
                            return;
                        }
                    }
                    out += '-';
                    x = -x;
                }
            }
            double whole = std::floor(x);
            if (whole == x && whole < 9.2e18) {
                integer(set, int64_t(whole), out, depth);
                return;
            }
            const Rule* rule = (x < 1 && set.proper) ? set.proper : set.improper;
            if (!rule || whole >= 9.2e18) {
                out += number_format(_l).format(x).as_string_view();
                return;
            }
            // the fraction's digits as the number's own shortest text has
            // them (123.45: 4 5), not those of x - whole in binary
            // (0.45000000000000284); x - whole itself is exact
            std::string digits = fraction_digits(x);
            apply(set, *rule, int64_t(whole), out, depth, x - whole, true, false, digits);
        }

        auto Speller::normal(const RuleSet& set, int64_t n) const noexcept -> const Rule* {
            const auto& rules = set.rules;
            size_t lo = 0, hi = rules.size();
            while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (rules[mid].base <= n) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            if (lo == 0) {
                return nullptr;
            }
            const Rule* r = &rules[lo - 1];
            if (lo >= 2 && r->divisor > 1 && n % r->divisor == 0 && r->base % r->divisor != 0
                && r->text.find("→") != std::string_view::npos) {
                return &rules[lo - 2];
            }
            return r;
        }

        bool Speller::passes_on(const Rule& r) noexcept {
            std::string_view t = r.text;
            return t.find('=') != std::string_view::npos && t.find("←") == std::string_view::npos
                && t.find("→") == std::string_view::npos && t.find('[') == std::string_view::npos
                && t.find("$(") == std::string_view::npos;
        }

        void Speller::apply(const RuleSet& set, const Rule& rule, int64_t n, StringOut& out, int depth, double fraction,
                   bool fractional, bool negative_real, std::string_view digits) {
            std::string_view t = rule.text;
            // a negative rule (divisor INT64_MAX): no quotient, the whole magnitude after
            bool whole_after = rule.divisor == INT64_MAX;
            int64_t q = fractional ? n : whole_after ? 0 : n / (rule.divisor ? rule.divisor : 1);
            int64_t r = fractional ? 0 : whole_after ? n : n % (rule.divisor ? rule.divisor : 1);
            bool remainder_zero = fractional ? fraction == 0 : r == 0;
            constexpr std::string_view Left = "←", Right = "→";
            size_t i = 0;
            std::vector<bool> skipping;   // the [...] parts, whether each is dropped
            auto dropped = [&] {
                for (bool s : skipping) {
                    if (s) {
                        return true;
                    }
                }
                return false;
            };
            while (i < t.size()) {
                if (t[i] == '[') {
                    skipping.push_back(remainder_zero);
                    ++i;
                    continue;
                }
                if (t[i] == ']') {
                    if (!skipping.empty()) {
                        skipping.pop_back();
                    }
                    ++i;
                    continue;
                }
                if (starts(t, i, "$(")) {
                    size_t end = t.find(")$", i);
                    if (end == std::string_view::npos) {
                        out.append(t.substr(i));
                        return;
                    }
                    if (!dropped()) {
                        plural_part(t.substr(i + 2, end - i - 2), q, out);
                    }
                    i = end + 2;
                    continue;
                }
                bool left = starts(t, i, Left), right = starts(t, i, Right);
                if (left || right || t[i] == '=') {
                    std::string_view mark = left ? Left : right ? Right : std::string_view("=");
                    size_t open = i + mark.size();
                    char kind = left ? 'L' : right ? 'R' : 'E';
                    if (right && starts(t, open, Right) && starts(t, open + Right.size(), Right)) {
                        kind = '3';
                        i = open + 2 * Right.size();
                        if (!dropped()) {
                            // rules-lint: ok the rules are the library's (CLDR's), not the number's: substitute calls apply back only for >>> (an earlier rule of the set), its other ways through integer and real, whose entry compares depth (TxtRecursionRows.SpellEveryLocaleOnASmallStack)
                            substitute(set, rule, Token{kind, {}}, n, q, r, fraction, fractional, out, depth, negative_real, digits);
                        }
                        continue;
                    }
                    size_t close = t.find(mark, open);
                    if (close == std::string_view::npos) {
                        out.append(t.substr(i));
                        return;
                    }
                    std::string_view what = t.substr(open, close - open);
                    size_t after = close + mark.size();
                    if (left && starts(t, after, Left)) {
                        after += Left.size();   // a doubled end, the numerator's in a fraction rule set
                    }
                    if (!dropped()) {
                        // rules-lint: ok the rules are the library's (CLDR's), not the number's: substitute calls apply back only for >>> (an earlier rule of the set), its other ways through integer and real, whose entry compares depth (TxtRecursionRows.SpellEveryLocaleOnASmallStack)
                        substitute(set, rule, Token{kind, what}, n, q, r, fraction, fractional, out, depth, negative_real, digits);
                    }
                    i = after;
                    continue;
                }
                if (!dropped()) {
                    out.push_back(t[i]);
                }
                ++i;
            }
        }

        void Speller::plural_part(std::string_view body, int64_t q, StringOut& out) const {
            size_t comma = body.find(',');
            if (comma == std::string_view::npos) {
                return;
            }
            bool ordinal = body.substr(0, comma) == "ordinal";
            plural p = ordinal ? ordinal_of(q < 0 ? -q : q, _l) : plural_of(q < 0 ? -q : q, _l);
            static constexpr std::string_view Names[] = {"zero", "one", "two", "few", "many", "other"};
            std::string_view rest = body.substr(comma + 1), other;
            while (!rest.empty()) {
                size_t open = rest.find('{');
                size_t close = rest.find('}', open);
                if (open == std::string_view::npos || close == std::string_view::npos) {
                    break;
                }
                std::string_view name = rest.substr(0, open), text = rest.substr(open + 1, close - open - 1);
                if (name == Names[size_t(p)]) {
                    out.append(text);
                    return;
                }
                if (name == "other") {
                    other = text;
                }
                rest = rest.substr(close + 1);
            }
            out.append(other);
        }

        auto Speller::fraction_digits(double x) -> std::string {
            char buf[32];
            auto res = std::to_chars(buf, buf + sizeof buf, x, std::chars_format::scientific);
            std::string_view s(buf, size_t(res.ptr - buf));
            size_t e = s.find('e');
            if (res.ec != std::errc() || e == std::string_view::npos) {
                return std::string();
            }
            std::string mantissa;   // the significant digits, without the point
            for (char c : s.substr(0, e)) {
                if (c != '.') {
                    mantissa.push_back(c);
                }
            }
            int exponent = 0;
            std::string_view ex = s.substr(e + 1);
            if (!ex.empty() && ex[0] == '+') {
                ex.remove_prefix(1);
            }
            std::from_chars(ex.data(), ex.data() + ex.size(), exponent);
            if (exponent >= 0) {
                size_t whole = size_t(exponent) + 1;
                return whole < mantissa.size() ? mantissa.substr(whole) : std::string();
            }
            return std::string(size_t(-exponent - 1), '0') + mantissa;
        }

        double Speller::fraction_value(std::string_view digits, double fallback) {
            if (digits.empty()) {
                return fallback;
            }
            std::string text = "0." + std::string(digits);
            double v = fallback;
            std::from_chars(text.data(), text.data() + text.size(), v);
            return v;
        }

        void Speller::substitute(const RuleSet& set, const Rule& rule, Token tok, int64_t n, int64_t q, int64_t r, double fraction,
                        bool fractional, StringOut& out, int depth, bool negative_real,
                        std::string_view digits) {
            const RuleSet* named = nullptr;
            bool is_pattern = false;
            if (!tok.what.empty()) {
                if (tok.what[0] == '%') {
                    named = _r.find(tok.what);
                } else {
                    is_pattern = true;
                }
            }
            const RuleSet& use = named ? *named : set;
            if (negative_real && (tok.kind == 'R' || tok.kind == '3')) {
                double v = _negative;
                if (is_pattern) {
                    pattern(tok.what, v, false, out);
                } else {
                    real(use, v, out, depth + 1);
                }
                return;
            }
            switch (tok.kind) {
            case 'E':
                if (is_pattern) {
                    pattern(tok.what, fractional ? double(n) + fraction : double(n), !fractional, out);
                } else if (fractional) {
                    real(use, double(n) + fraction, out, depth + 1);
                } else {
                    integer(use, n, out, depth + 1);
                }
                return;
            case 'L':
                if (is_pattern) {
                    pattern(tok.what, double(q), true, out);
                } else {
                    integer(use, q, out, depth + 1);
                }
                return;
            case 'R':
            case '3':
                if (fractional) {
                    if (named && tok.kind == 'R') {
                        fraction_set(*named, fraction_value(digits, fraction), out, depth);
                        return;
                    }
                    if (is_pattern) {
                        pattern(tok.what, fraction_value(digits, fraction), false, out);
                        return;
                    }
                    // digit by digit, apart by spaces (→→) or together (→→→)
                    for (size_t k = 0; k < digits.size(); ++k) {
                        if (k && tok.kind == 'R') {
                            out.push_back(' ');
                        }
                        integer(use, digits[k] - '0', out, depth + 1);
                    }
                    return;
                }
                if (is_pattern) {
                    pattern(tok.what, double(r), true, out);
                    return;
                }
                if (tok.kind == '3') {
                    // the rule before this one, not the one the remainder would choose
                    const Rule* before = nullptr;
                    for (const Rule& x : set.rules) {
                        if (&x == &rule) {
                            break;
                        }
                        before = &x;
                    }
                    if (before) {
                        // rules-lint: ok an earlier rule of the set: at most the set's rules, the library's (CLDR's)
                        apply(set, *before, r, out, depth + 1, 0.0, false);
                        return;
                    }
                }
                integer(use, r, out, depth + 1);
                return;
            default:
                return;
            }
        }

        void Speller::fraction_set(const RuleSet& set, double f, StringOut& out, int depth) {
            const Rule* best = nullptr;
            double best_error = 2;
            int64_t best_num = 0;
            for (const Rule& r : set.rules) {
                if (r.base <= 0) {
                    continue;
                }
                double num = std::round(f * double(r.base));
                double error = std::fabs(f - num / double(r.base));
                if (num != 0 && error < best_error - 1e-12) {
                    best_error = error;
                    best = &r;
                    best_num = int64_t(num);
                }
            }
            if (!best) {
                out += '0';
                return;
            }
            Rule as = *best;
            as.divisor = 1;
            apply(set, as, best_num, out, depth + 1, 0.0, false);
        }

        const RuleSet* set_of(const Rules& r, const spell_options& o) noexcept {
            if (!o.rule_set.empty()) {
                std::string name = "%" + std::string(o.rule_set.as_string_view());
                if (const RuleSet* s = r.find(name)) {
                    return s;
                }
                if (const RuleSet* s = r.find(std::string(o.rule_set.as_string_view()))) {
                    return s;
                }
                // a rule set the language lacks: the style's
            }
            std::string_view want = o.style == spell_style::cardinal ? "%spellout-cardinal"
                                  : o.style == spell_style::ordinal ? "%spellout-ordinal"
                                  : o.style == spell_style::numbering ? "%spellout-numbering"
                                  : o.style == spell_style::year ? "%spellout-numbering-year" : "%digits-ordinal";
            if (const RuleSet* s = r.find(want)) {
                return s;
            }
            for (const auto& s : r.sets) {
                if (s->name.substr(0, want.size()) == want && (s->name.size() == want.size() || s->name[want.size()] == '-')) {
                    return s.get();
                }
            }
            if (o.style == spell_style::cardinal) {
                return r.find("%spellout-numbering");
            }
            return nullptr;
        }

        string spell_integer(int64_t n, const locale& l, const spell_options& o) {
        const detail::spell::Rules* r = detail::spell::rules_of(l);
        const detail::spell::RuleSet* set = r ? detail::spell::set_of(*r, o) : nullptr;
        if (!set) {
            return number_format(l).format(n);
        }
        detail::StringOut out;
        detail::spell::Speller(*r, l).integer(*set, n, out);
        return out.finish();
        }

        string spell_real(double x, const locale& l, const spell_options& o) {
        const detail::spell::Rules* r = detail::spell::rules_of(l);
        const detail::spell::RuleSet* set = r ? detail::spell::set_of(*r, o) : nullptr;
        if (!set) {
            return number_format(l).format(x);
        }
        detail::StringOut out;
        detail::spell::Speller(*r, l).real(*set, x, out);
        return out.finish();
        }
    }

    vector<string> spell_rule_sets(const locale& l) {
        vector<string> out;
        if (const detail::spell::Rules* r = detail::spell::rules_of(l)) {
            for (const auto& s : r->sets) {
                if (s->name.size() > 1 && s->name[1] != '%') {
                    out.push_back(string(s->name.substr(1)));
                }
            }
        }
        return out;
    }

    string spell_amount(double amount, const currency& c, const locale& l, const spell_options& o) {
        int digits = c.digits();
        double scale = std::pow(10.0, digits);
        double magnitude = std::fabs(amount);
        // in the range of int64_t in minor units (NaN is not); past it, an
        // infinity or NaN, the units are spelled as a double and there are
        // no minor units to write (a double of 2^63 has no cents anyway)
        bool exact = magnitude * scale < 9.2e18;
        double rounded = exact ? std::nearbyint(magnitude * scale) : 0;
        double whole = exact ? std::floor(rounded / scale) : std::floor(magnitude);
        int64_t minor = exact ? int64_t(rounded - whole * scale) : 0;
        int64_t units = exact ? int64_t(whole) : 0;
        detail::StringOut out;
        if (amount < 0 && (rounded != 0 || !exact)) {
            const detail::spell::Rules* r = detail::spell::rules_of(l);
            const detail::spell::RuleSet* set = r ? detail::spell::set_of(*r, o) : nullptr;
            std::string_view minus = "-";
            if (set && set->negative) {
                // the language's word of a negative number, before the spelled units
                detail::StringOut word;
                detail::spell::Speller(*r, l).integer(*set, -1, word);
                const std::string_view w = word.view();
                size_t one = w.rfind(' ');
                if (one == std::string_view::npos) {
                    out += minus;
                } else {
                    out += w.substr(0, one);
                    out += ' ';
                }
            } else {
                out += minus;
            }
        }
        out += std::string_view(exact ? spell_out(units, l, o) : detail::spell::spell_real(whole, l, o));
        out += ' ';
        out += std::string_view(c.display_name(l, exact ? plural_of(units, l) : plural_of(whole, l)));
        if (digits > 0) {
            std::string m = std::to_string(minor);
            out += ' ';
            out.append(size_t(digits) > m.size() ? size_t(digits) - m.size() : 0, '0');
            out += m;
            out += '/';
            out += std::to_string(int64_t(scale));
        }
        return out.finish();
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::spell {
        void Speller::pattern(std::string_view p, double v, bool integral, StringOut& out) const {
            number_options o;
            o.grouping = p.find(',') != std::string_view::npos;
            size_t dot = p.find('.');
            if (dot == std::string_view::npos || integral) {
                o.max_fraction = integral ? 0 : 3;
            } else {
                int min = 0, max = 0;
                for (char c : p.substr(dot + 1)) {
                    max += c == '0' || c == '#';
                    min += c == '0';
                }
                o.min_fraction = min;
                o.max_fraction = max;
            }
            number_format f(_l, o);
            if (o.grouping) {
                // the pattern's own group sizes, from its first separator (no
                // locale's minimum of grouping digits: 1.000.º in Spanish)
                std::string_view whole = p.substr(0, dot);
                size_t last = whole.rfind(',');
                size_t before = last ? whole.rfind(',', last - 1) : std::string_view::npos;
                int first = int(whole.size() - last - 1);
                int rest = before == std::string_view::npos ? first : int(last - before - 1);
                if (first > 0 && rest > 0) {
                    detail::cldr::NumberAccess::set_grouping(f, first, rest);
                }
            }
            if (integral && v > -9.2e18 && v < 9.2e18) {
                out.append(f.format(int64_t(v)).as_string_view());
            } else {   // a fraction, or a magnitude past int64_t (that of INT64_MIN): the double, its digits whole
                out.append(f.format(v).as_string_view());
            }
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::spell {
        auto Rules::find(std::string_view name) const noexcept -> const RuleSet* {
            for (const auto& s : sets) {
                if (s->name == name) {
                    return s.get();
                }
            }
            return nullptr;
        }

        std::vector<std::unique_ptr<Rules>>& rules_store() noexcept {
            thread_local std::vector<std::unique_ptr<Rules>> cache;
            return cache;
        }

        Speller::Speller(const Rules& r, const locale& l) noexcept
        : _r(r)
        , _l(l) {
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail::spell {
        const std::vector<std::unique_ptr<Rules>>& rules_cache() noexcept {
            return rules_store();
        }
    }
}
