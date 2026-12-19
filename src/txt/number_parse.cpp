//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/number_parse.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/currency.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/number.h>
#include <sgcl/txt/number_parse.h>
#include <sgcl/core/aliases.h>
#include <sgcl/txt/format.h>
#include <src/txt/detail/cldr_currencies.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail::cldr {
        auto CurrencySymbolIndex::of(uint16_t index) -> const CurrencySymbolIndex& {
            thread_local CurrencySymbolIndex x;
            if (x.locale != index) {
                x._build(index);
            }
            return x;
        }

        void CurrencySymbolIndex::_build(uint16_t index) {
            locale = index;
            by_first.clear();
            for (uint16_t packed : CurrencyCodes) {
                currency c = CurrencyAccess::make(packed);
                std::string_view t = currency_text(c, index, false).text;
                if (!t.empty()) {
                    by_first.push_back({t, c});
                }
            }
            by_last = by_first;
            auto bucket = [](std::vector<Entry>& v, uint16_t* at, bool last) {
                auto key = [last](const Entry& e) { return uint8_t(last ? e.text.back() : e.text.front()); };
                std::stable_sort(v.begin(), v.end(), [&](const Entry& x, const Entry& y) { return key(x) < key(y); });
                size_t k = 0;
                for (int byte = 0; byte < 256; ++byte) {
                    at[byte] = uint16_t(k);
                    while (k < v.size() && key(v[k]) == byte) {
                        ++k;
                    }
                }
                at[256] = uint16_t(k);
            };
            bucket(by_first, first_at, false);
            bucket(by_last, last_at, true);
        }

        NumberParser::NumberParser(const number_format& f, std::string_view text) noexcept
        : _f(f)
        , _s(text) {
            const number_options& o = f.options();
            _currency = o.style == number_style::currency || o.style == number_style::accounting
                     || o.style == number_style::currency_compact;
            _decimal = NumberAccess::symbol(f, _currency ? SysCurrencyDecimal : SysDecimal);
            _group = NumberAccess::symbol(f, _currency ? SysCurrencyGroup : SysGroup);
            if (_decimal.empty()) {
                _decimal = NumberAccess::symbol(f, SysDecimal);
            }
            if (_group.empty()) {
                _group = NumberAccess::symbol(f, SysGroup);
            }
            _digits = NumberAccess::symbol(f, SysDigits);
            _g1 = NumberAccess::pattern(f, PatGroup1);
            _g2 = NumberAccess::pattern(f, PatGroup2);
        }

        bool NumberParser::read(std::string& decimal, currency& found) noexcept {
            size_t from = 0, to = _s.size();
            // the spaces around the whole
            while (from < to) {
                auto [c, n] = utf8::decode(_s, from);
                if (!parse_space(c)) {
                    break;
                }
                from += n;
            }
            while (to > from) {
                auto [c, n] = utf8::decode_last(_s, to);
                if (!parse_space(c)) {
                    break;
                }
                to -= n;
            }
            if (from == to) {
                return _fail("a number expected", from);
            }
            std::string_view pp = number_text(NumberAccess::pattern(_f, PatPrefix));
            std::string_view ps = number_text(NumberAccess::pattern(_f, PatSuffix));
            std::string_view np = number_text(NumberAccess::pattern(_f, PatNegPrefix));
            std::string_view ns = number_text(NumberAccess::pattern(_f, PatNegSuffix));
            // the negative pattern first: its affixes hold more (a minus)
            for (int sign = 0; sign < 3; ++sign) {
                std::string_view pre = sign == 0 ? np : pp;
                std::string_view suf = sign == 0 ? ns : ps;
                bool negative = sign == 0;
                bool plus = sign == 2;   // the positive pattern with a plus sign before it
                size_t a = from, b = to;
                currency c1, c2;
                bool had1 = false, had2 = false;
                if (plus) {
                    if (!_sign_at(a, NumberAccess::symbol(_f, SysPlus), "+")) {
                        continue;
                    }
                    _skip_space(a, b);
                }
                if (!_affix_front(pre, a, b, c1, had1) || !_affix_back(suf, a, b, c2, had2)) {
                    continue;
                }
                if (negative && pre == pp && suf == ps) {
                    continue;   // a negative pattern no different from the positive one: no sign in it
                }
                std::string digits;
                size_t fault_at = 0;
                const char* fault = nullptr;
                if (!_number(a, b, digits, fault, fault_at)) {
                    _fail(fault, fault_at);
                    // a worse pattern is not tried for a number that is wrong in itself
                    if (fault_at > a) {
                        return false;
                    }
                    continue;
                }
                if (_currency) {
                    if (!had1 && !had2) {
                        return _fail("a currency's symbol or code expected", from);
                    }
                    found = had1 ? c1 : c2;
                }
                if (negative && digits != "0") {
                    decimal.reserve(digits.size() + 1);
                    decimal.assign(1, '-');
                    decimal.append(digits);
                } else {
                    decimal = std::move(digits);   // not copied: up to 100 KB of an exponent's zeros
                }
                _why = nullptr;
                return true;
            }
            if (!_why) {
                // a number with no currency where the format of currencies
                // wants one: that is what is missing, not the number
                size_t a = from;
                std::string digits;
                size_t fault_at = 0;
                const char* fault = nullptr;
                if (_currency) {
                    (void)_sign_at(a, NumberAccess::symbol(_f, SysMinus), "-");
                    if (_number(a, to, digits, fault, fault_at)) {
                        return _fail("a currency's symbol or code expected", from);
                    }
                }
                _fail("the text is not a number in this locale's form", from);
            }
            return false;
        }

        bool NumberParser::_fail(const char* why, size_t at) noexcept {
            if (!_why) {
                _why = why;
                _at = at;
            }
            return false;
        }

        void NumberParser::_skip_space(size_t& a, size_t b) const noexcept {
            while (a < b) {
                auto [c, n] = utf8::decode(_s, a);
                if (!parse_space(c)) {
                    return;
                }
                a += n;
            }
        }

        void NumberParser::_skip_space_back(size_t a, size_t& b) const noexcept {
            while (b > a) {
                auto [c, n] = utf8::decode_last(_s, b);
                if (!parse_space(c)) {
                    return;
                }
                b -= n;
            }
        }

        bool NumberParser::_sign_at(size_t& a, std::string_view symbol, std::string_view ascii) const noexcept {
            std::string_view rest = _s.substr(a);
            // the locale's symbol may carry marks of direction (U+200E, U+061C)
            for (std::string_view s : {symbol, ascii, ascii == "-" ? std::string_view("−") : std::string_view()}) {
                if (!s.empty() && rest.substr(0, s.size()) == s) {
                    a += s.size();
                    return true;
                }
            }
            // the symbol without its marks of direction
            std::string bare;
            for (size_t i = 0; i < symbol.size();) {
                auto [c, n] = utf8::decode(symbol, i);
                if (c != U'‎' && c != U'‏' && c != U'؜') {
                    bare.append(symbol.substr(i, n));
                }
                i += n;
            }
            if (!bare.empty() && rest.substr(0, bare.size()) == bare) {
                a += bare.size();
                return true;
            }
            return false;
        }

        bool NumberParser::_sign_before(size_t a, size_t& b, std::string_view symbol, std::string_view ascii) const noexcept {
            std::string_view head = _s.substr(a, b - a);
            for (std::string_view s : {symbol, ascii, ascii == "-" ? std::string_view("−") : std::string_view()}) {
                if (!s.empty() && head.size() >= s.size() && head.substr(head.size() - s.size()) == s) {
                    b -= s.size();
                    return true;
                }
            }
            return false;
        }

        bool NumberParser::_currency_front(size_t& a, size_t b, currency& out) const noexcept {
            size_t best = 0;
            auto try_text = [&](std::string_view t, const currency& c) {
                if (t.size() > best && t.size() <= b - a && _s.substr(a, t.size()) == t) {
                    best = t.size();
                    out = c;
                }
            };
            _own_currency_texts(try_text);
            if (a < b) {
                const auto& x = CurrencySymbolIndex::of(NumberAccess::index(_f));
                uint8_t byte = uint8_t(_s[a]);
                for (size_t k = x.first_at[byte]; k < x.first_at[byte + 1]; ++k) {
                    try_text(x.by_first[k].text, x.by_first[k].what);
                }
            }
            if (b - a >= 3 && _is_code(_s.substr(a, 3)) && (b - a == 3 || !_letter(uint8_t(_s[a + 3])))
                && best < 3) {
                out = *CurrencyAccess::parse(_s.substr(a, 3));
                best = 3;
            }
            a += best;
            return best > 0;
        }

        bool NumberParser::_currency_back(size_t a, size_t& b, currency& out) const noexcept {
            size_t best = 0;
            auto try_text = [&](std::string_view t, const currency& c) {
                if (t.size() > best && t.size() <= b - a && _s.substr(b - t.size(), t.size()) == t) {
                    best = t.size();
                    out = c;
                }
            };
            _own_currency_texts(try_text);
            if (a < b) {
                const auto& x = CurrencySymbolIndex::of(NumberAccess::index(_f));
                uint8_t byte = uint8_t(_s[b - 1]);
                for (size_t k = x.last_at[byte]; k < x.last_at[byte + 1]; ++k) {
                    try_text(x.by_last[k].text, x.by_last[k].what);
                }
            }
            if (b - a >= 3 && _is_code(_s.substr(b - 3, 3)) && (b - a == 3 || !_letter(uint8_t(_s[b - 4])))
                && best < 3) {
                out = *CurrencyAccess::parse(_s.substr(b - 3, 3));
                best = 3;
            }
            b -= best;
            return best > 0;
        }

        bool NumberParser::_is_code(std::string_view s) noexcept {
            for (char c : s) {
                if (c < 'A' || c > 'Z') {
                    return false;
                }
            }
            return s.size() == 3;
        }

        bool NumberParser::_affix_front(std::string_view affix, size_t& a, size_t b, currency& c, bool& had) const noexcept {
            for (size_t i = 0; i < affix.size();) {
                char k = affix[i];
                if (k == '\x01') {
                    if (!_sign_at(a, NumberAccess::symbol(_f, SysMinus), "-")) {
                        return false;
                    }
                    ++i;
                } else if (k == '\x02') {
                    if (!_sign_at(a, NumberAccess::symbol(_f, SysPlus), "+")) {
                        return false;
                    }
                    ++i;
                } else if (k == '\x03' || k == '\x04') {
                    bool permille = k == '\x04' || _f.options().style == number_style::permille;
                    if (!_sign_at(a, NumberAccess::symbol(_f, permille ? SysPerMille : SysPercent), permille ? "‰" : "%")) {
                        return false;
                    }
                    ++i;
                } else if (k == '\x05') {
                    if (!_currency_front(a, b, c)) {
                        return false;
                    }
                    had = true;
                    ++i;
                } else {
                    auto [ch, n] = utf8::decode(affix, i);
                    if (parse_space(ch)) {
                        _skip_space(a, b);
                    } else {
                        if (_s.substr(a, n) != affix.substr(i, n)) {
                            return false;
                        }
                        a += n;
                    }
                    i += n;
                }
                if (a > b) {
                    return false;
                }
            }
            _skip_space(a, b);   // a space the pattern does not have, between a symbol and the number
            return true;
        }

        bool NumberParser::_affix_back(std::string_view affix, size_t a, size_t& b, currency& c, bool& had) const noexcept {
            for (size_t i = affix.size(); i > 0;) {
                char k = affix[i - 1];
                if (k == '\x01') {
                    if (!_sign_before(a, b, NumberAccess::symbol(_f, SysMinus), "-")) {
                        return false;
                    }
                    --i;
                } else if (k == '\x02') {
                    if (!_sign_before(a, b, NumberAccess::symbol(_f, SysPlus), "+")) {
                        return false;
                    }
                    --i;
                } else if (k == '\x03' || k == '\x04') {
                    bool permille = k == '\x04' || _f.options().style == number_style::permille;
                    if (!_sign_before(a, b, NumberAccess::symbol(_f, permille ? SysPerMille : SysPercent), permille ? "‰" : "%")) {
                        return false;
                    }
                    --i;
                } else if (k == '\x05') {
                    if (!_currency_back(a, b, c)) {
                        return false;
                    }
                    had = true;
                    --i;
                } else {
                    auto [ch, n] = utf8::decode_last(affix, i);
                    if (parse_space(ch)) {
                        _skip_space_back(a, b);
                    } else {
                        if (b - a < n || _s.substr(b - n, n) != affix.substr(i - n, n)) {
                            return false;
                        }
                        b -= n;
                    }
                    i -= n;
                }
            }
            _skip_space_back(a, b);
            return true;
        }

        int NumberParser::_digit(size_t i, size_t& width) const noexcept {
            uint8_t c = uint8_t(_s[i]);
            if (c >= '0' && c <= '9') {
                width = 1;
                return c - '0';
            }
            if (_digits.size() > 10 && c >= 0x80) {
                size_t w = _digits.size() / 10;
                for (int v = 0; v < 10; ++v) {
                    if (_s.substr(i, w) == _digits.substr(size_t(v) * w, w)) {
                        width = w;
                        return v;
                    }
                }
            }
            return -1;
        }

        bool NumberParser::_group_at(size_t i, size_t b, size_t& width) const noexcept {
            if (_group.empty() || i >= b) {
                return false;
            }
            if (!_group.empty() && _s.substr(i, _group.size()) == _group && i + _group.size() <= b) {
                width = _group.size();
                return true;
            }
            auto [g, gn] = utf8::decode(_group, 0);
            auto [c, n] = utf8::decode(_s, i);
            if (parse_space(g) && parse_space(c)) {
                width = n;
                return true;
            }
            // the apostrophes of Switzerland: the typographic and the ASCII one
            if ((g == U'’' || g == U'\'') && (c == U'’' || c == U'\'')) {
                width = n;
                return true;
            }
            return false;
        }

        bool NumberParser::_number(size_t a, size_t b, std::string& out, const char*& fault, size_t& fault_at) const noexcept {
            std::string_view body = _s.substr(a, b - a);
            if (body == NumberAccess::symbol(_f, SysInfinity) || body == "∞") {
                out = "inf";
                return true;
            }
            if (body == NumberAccess::symbol(_f, SysNaN)) {
                out = "nan";
                return true;
            }
            std::string integer, fraction;
            std::vector<size_t> groups;   // the digits of each group of the integer, where it is grouped
            size_t run = 0;
            bool grouped = false;
            size_t i = a;
            while (i < b) {
                size_t w = 0;
                int v = _digit(i, w);
                if (v >= 0) {
                    integer.push_back(char('0' + v));
                    ++run;
                    i += w;
                    continue;
                }
                if (run > 0 && i + 1 < b && _group_at(i, b, w)) {
                    size_t w2 = 0;
                    if (i + w < b && _digit(i + w, w2) >= 0) {
                        groups.push_back(run);
                        run = 0;
                        grouped = true;
                        i += w;
                        continue;
                    }
                }
                break;
            }
            if (grouped) {
                groups.push_back(run);
                size_t g1 = _g1 ? _g1 : 3, g2 = _g2 ? _g2 : g1;
                for (size_t k = 0; k < groups.size(); ++k) {
                    size_t want = k + 1 == groups.size() ? g1 : g2;
                    bool ok = k == 0 ? groups[k] >= 1 && groups[k] <= want : groups[k] == want;
                    if (!ok) {
                        fault = "a separator of groups where the locale's groups do not put one";
                        fault_at = a;
                        return false;
                    }
                }
            }
            if (i < b && _s.substr(i, _decimal.size()) == _decimal && !_decimal.empty()) {
                i += _decimal.size();
                while (i < b) {
                    size_t w = 0;
                    int v = _digit(i, w);
                    if (v < 0) {
                        break;
                    }
                    fraction.push_back(char('0' + v));
                    i += w;
                }
                if (fraction.empty() && integer.empty()) {
                    fault = "digits expected";
                    fault_at = i;
                    return false;
                }
            }
            if (integer.empty() && fraction.empty()) {
                fault = "digits expected";
                fault_at = i;
                return false;
            }
            long long exponent = 0;
            if (i < b && _f.options().style == number_style::scientific) {
                std::string_view e = NumberAccess::symbol(_f, SysExponential);
                if (!e.empty() && _s.substr(i, e.size()) == e) {
                    i += e.size();
                } else if (_s[i] == 'E' || _s[i] == 'e') {
                    ++i;
                } else {
                    fault = "an exponent expected";
                    fault_at = i;
                    return false;
                }
                bool neg = false;
                size_t ii = i;
                if (_sign_at(ii, NumberAccess::symbol(_f, SysMinus), "-")) {
                    neg = true;
                    i = ii;
                } else if (_sign_at(ii, NumberAccess::symbol(_f, SysPlus), "+")) {
                    i = ii;
                }
                size_t start = i;
                while (i < b) {
                    size_t w = 0;
                    int v = _digit(i, w);
                    if (v < 0) {
                        break;
                    }
                    exponent = exponent * 10 + v;
                    if (exponent > 100000) {
                        fault = "an exponent past 100000";
                        fault_at = start;
                        return false;
                    }
                    i += w;
                }
                if (i == start) {
                    fault = "the digits of an exponent expected";
                    fault_at = i;
                    return false;
                }
                exponent = neg ? -exponent : exponent;
            }
            if (i != b) {
                fault = "a character that is no part of a number here";
                fault_at = i;
                return false;
            }
            // percent and per mille: the point two or three places left
            number_style st = _f.options().style;
            if (st == number_style::percent) {
                exponent -= 2;
            } else if (st == number_style::permille) {
                exponent -= 3;
            }
            out = canonical(integer, fraction, exponent);
            return true;
        }

        auto NumberParser::canonical(std::string integer, std::string fraction, long long exponent) -> std::string {
            std::string all = integer + fraction;
            long long point = (long long)integer.size() + exponent;
            size_t lead = 0;
            while (lead < all.size() && all[lead] == '0') {
                ++lead;
            }
            if (lead == all.size()) {
                return "0";
            }
            all = all.substr(lead);
            point -= (long long)lead;
            while (!all.empty() && all.back() == '0' && (long long)all.size() > point) {
                all.pop_back();
            }
            // written once into a string of its size: the zeros an exponent
            // spells out (up to 100 000, the exact value's contract, DESIGN
            // 564 point 6) are not made again by the concatenations
            std::string out;
            if (point <= 0) {
                out.reserve(2 + size_t(-point) + all.size());
                out.append("0.");
                out.append(size_t(-point), '0');
                out.append(all);
            } else if (point >= (long long)all.size()) {
                out.reserve(size_t(point));
                out.append(all);
                out.append(size_t(point - (long long)all.size()), '0');
            } else {
                out.reserve(all.size() + 1);
                out.append(all, 0, size_t(point));
                out.push_back('.');
                out.append(all, size_t(point));
            }
            return out;
        }

        expected<std::string, number_parse_error> parse_decimal_text(std::string_view text, const number_format& f,
                                                                            currency* found) noexcept {
            NumberParser p(f, text);
            std::string decimal;
            currency c;
            if (!p.read(decimal, c)) {
                return unexpected(number_parse_error(
                    format("sgcl::txt: {} (at byte {} of the text)", p.why(), p.at()), p.at()));
            }
            if (found) {
                *found = c;
            }
            return std::move(decimal);   // moved, not copied: the text may be 100 KB of an exponent's zeros
        }

        double double_of_decimal(const std::string& d) noexcept {
            if (d == "inf" || d == "-inf") {
                return d[0] == '-' ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
            }
            if (d == "nan" || d == "-nan") {
                return std::numeric_limits<double>::quiet_NaN();
            }
            return double_of_text(d);   // out of range: ±inf or ±0, as the digits say
        }
    }

    expected<double, number_parse_error> parse_number(string_view text, const locale& l,
                                                            const number_options& o) noexcept {
        auto d = detail::cldr::parse_decimal_text(text, number_format(l, o), nullptr);
        if (!d) {
            return unexpected(d.error());
        }
        return detail::cldr::double_of_decimal(*d);
    }

    expected<string, number_parse_error> parse_decimal(string_view text, const locale& l,
                                                             const number_options& o) noexcept {
        auto d = detail::cldr::parse_decimal_text(text, number_format(l, o), nullptr);
        if (!d) {
            return unexpected(d.error());
        }
        return string(std::string_view(*d));
    }

    expected<parsed_amount, number_parse_error> parse_currency(string_view text, const locale& l,
                                                                     const number_options& o) noexcept {
        number_options with = o;
        if (with.style != number_style::accounting) {
            with.style = number_style::currency;
        }
        currency c;
        auto d = detail::cldr::parse_decimal_text(text, number_format(l, with), &c);
        if (!d) {
            return unexpected(d.error());
        }
        return parsed_amount{string(std::string_view(*d)), c};
    }
}

namespace sgcl::inline v1::txt {
    expected<double, number_parse_error> parse_percent(string_view text, const locale& l) noexcept {
        number_options o;
        o.style = number_style::percent;
        return parse_number(text, l, o);
    }
}
