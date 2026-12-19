//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/json_relaxed.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/error.h>
#include <sgcl/txt/detail/tables.h>

#include <sgcl/encoding/detail/json_relaxed.h>
#include <sgcl/txt/detail/identifier_tables.h>
#include <charconv>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    double json5_out_of_range(std::string_view literal) noexcept {
        if (literal == Json5NaN) {
            return __builtin_nan("");
        }
        return !literal.empty() && literal[0] == '-' ? -__builtin_inf() : __builtin_inf();
    }

    uint64_t JsonOffsetMap::to_text(uint64_t at) const noexcept {
        if (points.empty()) {
            return at;
        }
        auto it = std::upper_bound(points.begin(), points.end(), at, [](uint64_t x, const auto& p) { return x < p.first; });
        if (it == points.begin()) {
            return at;
        }
        --it;
        return it->second + (at - it->first);
    }

    bool JsonRelaxer::run(error& failed) {
        if (!_mode.json5) {
            return _jsonc(failed);
        }
        _out.clear();
        _out.reserve(_in.size() + _in.size() / 8);
        _map.points.clear();
        const size_t n = _in.size();
        const uint8_t* plain = _mode.json5 ? RelaxedClass.json5 : RelaxedClass.jsonc;
        while (_i < n) {
            // a run of bytes that change nothing but whether something
            // significant came, copied as one
            {
                const size_t from = _i;
                uint8_t seen = 0;
                while (_i < n) {
                    const uint8_t k = plain[uint8_t(_in[_i])];
                    if (!k) {
                        break;
                    }
                    seen |= k;
                    ++_i;
                }
                if (_i != from) {
                    _out.append(_in.data() + from, _i - from);
                    if (seen & 2) {
                        _significant();
                    }
                    continue;
                }
            }
            const char c = _in[_i];
            switch (c) {
                case ' ':
                case '\t':
                case '\n':
                case '\r':
                    _out += c;
                    ++_i;
                    continue;
                case '/':
                    if (_mode.comments && _i + 1 < n && (_in[_i + 1] == '/' || _in[_i + 1] == '*')) {
                        if (!_comment(failed)) {
                            return false;
                        }
                        continue;
                    }
                    break;
                case ',': {
                    // a comma after a value only: one after '[', '{' or
                    // another comma is the strict parser's to refuse
                    const char before = _prev;
                    _significant();
                    if (_mode.trailing_commas && before != ',' && before != '[' && before != '{') {
                        _comma = _out.size();
                    }
                    _prev = ',';
                    _out += c;
                    ++_i;
                    _expect_key = !_stack.empty() && _stack.back() == '{';
                    continue;
                }
                case ']':
                case '}':
                    if (_comma != npos) {
                        _out[_comma] = ' ';
                    }
                    _comma = npos;
                    if (!_stack.empty()) {
                        _stack.pop_back();
                    }
                    _out += c;
                    ++_i;
                    _expect_key = false;
                    _prev = c;
                    continue;
                case '{':
                case '[':
                    _significant();
                    _prev = c;
                    _stack.push_back(c);
                    _out += c;
                    ++_i;
                    _expect_key = c == '{';
                    continue;
                case ':':
                    _significant();
                    _out += c;
                    ++_i;
                    _expect_key = false;
                    continue;
                case '"':
                    _significant();
                    if (!(_mode.json5 ? _string5(failed) : _string())) {
                        return _mode.json5 ? false : _rest();
                    }
                    _expect_key = false;
                    continue;
                default:
                    break;
            }
            if (!_mode.json5) {
                _significant();
                _out += c;
                ++_i;
                continue;
            }
            if (_json5_space(failed)) {
                continue;
            }
            _significant();
            if (c == '\'') {
                if (!_string5(failed)) {
                    return false;
                }
                _expect_key = false;
                continue;
            }
            if (_expect_key && !_stack.empty() && _stack.back() == '{' && _identifier_key()) {
                _expect_key = false;
                continue;
            }
            if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 'I' || c == 'N') {
                if (!_number(failed)) {
                    return false;
                }
                continue;
            }
            // anything else is the strict parser's to judge, as it is
            _out += c;
            ++_i;
        }
        _sync();
        return true;
    }

    bool JsonRelaxer::_jsonc(error& failed) {
        _map.points.clear();
        _out.assign(_in.data(), _in.size());
        const size_t n = _in.size();
        const uint8_t* cls = RelaxedClass.jsonc;
        char prev = 0;
        size_t comma = npos;
        size_t i = 0;
        while (i < n) {
            const char c = _in[i];
            const uint8_t k = cls[uint8_t(c)];
            if (k) {
                if (k == 2) {
                    prev = 0;
                    comma = npos;
                }
                ++i;
                continue;
            }
            switch (c) {
                case '"': {
                    // to the quote no odd run of backslashes escapes
                    size_t j = i + 1;
                    for (;;) {
                        const void* q = j < n ? std::memchr(_in.data() + j, '"', n - j) : nullptr;
                        if (!q) {
                            return true;   // not closed: the strict parser says so
                        }
                        const size_t at = size_t(static_cast<const char*>(q) - _in.data());
                        size_t backslashes = 0;
                        while (at - backslashes > i + 1 && _in[at - backslashes - 1] == '\\') {
                            ++backslashes;
                        }
                        j = at + 1;
                        if (backslashes % 2 == 0) {
                            break;
                        }
                    }
                    i = j;
                    prev = 0;
                    comma = npos;
                    continue;
                }
                case '/':
                    if (_mode.comments && i + 1 < n && _in[i + 1] == '/') {
                        while (i < n && _in[i] != '\n' && _in[i] != '\r') {
                            _out[i++] = ' ';
                        }
                        continue;
                    }
                    if (_mode.comments && i + 1 < n && _in[i + 1] == '*') {
                        const size_t start = i;
                        _out[i] = _out[i + 1] = ' ';
                        i += 2;
                        for (;;) {
                            if (i + 1 >= n) {
                                return _fail(failed, errc::unexpected_end, start, "a comment /* without its */");
                            }
                            if (_in[i] == '*' && _in[i + 1] == '/') {
                                _out[i] = _out[i + 1] = ' ';
                                i += 2;
                                break;
                            }
                            if (_in[i] != '\n' && _in[i] != '\r') {
                                _out[i] = ' ';
                            }
                            ++i;
                        }
                        continue;
                    }
                    prev = 0;
                    comma = npos;
                    ++i;
                    continue;
                case ',':
                    // a comma after a value only: one after '[', '{' or
                    // another comma is the strict parser's to refuse
                    comma = _mode.trailing_commas && prev != ',' && prev != '[' && prev != '{' ? i : npos;
                    prev = ',';
                    ++i;
                    continue;
                case ']':
                case '}':
                    if (comma != npos) {
                        _out[comma] = ' ';
                    }
                    comma = npos;
                    prev = c;
                    ++i;
                    continue;
                case '[':
                case '{':
                    comma = npos;
                    prev = c;
                    ++i;
                    continue;
                default:   // ':'
                    comma = npos;
                    prev = 0;
                    ++i;
                    continue;
            }
        }
        return true;
    }

    void JsonRelaxer::_sync() {
        const int64_t delta = int64_t(_out.size()) - int64_t(_i);
        if (delta != _delta) {
            _map.points.emplace_back(uint64_t(_out.size()), uint64_t(_i));
            _delta = delta;
        }
    }

    bool JsonRelaxer::_comment(error& failed) {
        const size_t n = _in.size();
        const size_t start = _i;
        if (_in[_i + 1] == '/') {
            while (_i < n && _in[_i] != '\n' && _in[_i] != '\r' && !(_mode.json5 && _line_separator(_i))) {
                _out += ' ';
                ++_i;
            }
            return true;
        }
        _out += "  ";
        _i += 2;
        for (;;) {
            if (_i + 1 >= n) {
                _out.append(n - _i, ' ');
                _i = n;
                return _fail(failed, errc::unexpected_end, start, "a comment /* without its */");
            }
            if (_in[_i] == '*' && _in[_i + 1] == '/') {
                _out += "  ";
                _i += 2;
                return true;
            }
            const char c = _in[_i];
            _out += c == '\n' || c == '\r' ? c : ' ';
            ++_i;
        }
    }

    auto JsonRelaxer::_point(size_t i, int& len) const noexcept -> char32_t {
        len = utf8_sequence(_in.data() + i, _in.data() + _in.size());
        if (len <= 0) {
            len = 0;
            return 0;
        }
        const uint8_t* p = reinterpret_cast<const uint8_t*>(_in.data() + i);
        switch (len) {
            case 1: return p[0];
            case 2: return char32_t(p[0] & 0x1F) << 6 | (p[1] & 0x3F);
            case 3: return char32_t(p[0] & 0x0F) << 12 | char32_t(p[1] & 0x3F) << 6 | (p[2] & 0x3F);
            default: return char32_t(p[0] & 0x07) << 18 | char32_t(p[1] & 0x3F) << 12 | char32_t(p[2] & 0x3F) << 6 | (p[3] & 0x3F);
        }
    }

    bool JsonRelaxer::_json5_space(error&) {
        const char c = _in[_i];
        if (c == '\v' || c == '\f') {
            _out += ' ';
            ++_i;
            return true;
        }
        if (uint8_t(c) < 0x80) {
            return false;
        }
        int len = 0;
        const char32_t u = _point(_i, len);
        const bool space = u == 0xA0 || u == 0xFEFF || u == 0x2028 || u == 0x2029 || u == 0x1680 || (u >= 0x2000 && u <= 0x200A)
            || u == 0x202F || u == 0x205F || u == 0x3000;
        if (!space) {
            return false;
        }
        _out.append(size_t(len), ' ');
        _i += size_t(len);
        return true;
    }

    void JsonRelaxer::_escape_point(uint32_t u) {
        static constexpr char Hex[] = "0123456789abcdef";
        _out += "\\u00";
        _out += Hex[(u >> 4) & 15];
        _out += Hex[u & 15];
    }

    bool JsonRelaxer::_string5(error& failed) {
        const size_t n = _in.size();
        const char quote = _in[_i];
        const size_t start = _i;
        _out += '"';
        ++_i;
        for (;;) {
            if (_i >= n) {
                _sync();
                return _fail(failed, errc::unexpected_end, n, "unexpected end of input inside a string");
            }
            {
                // a run of characters JSON takes as they are
                const size_t from = _i;
                while (_i < n) {
                    const uint8_t b = uint8_t(_in[_i]);
                    if (b < 0x20 || b == '"' || b == '\'' || b == '\\') {
                        break;
                    }
                    ++_i;
                }
                if (_i != from) {
                    _out.append(_in.data() + from, _i - from);
                    continue;
                }
            }
            const char c = _in[_i];
            if (c == quote) {
                _out += '"';
                ++_i;
                _sync();
                return true;
            }
            if (c == '\n' || c == '\r') {
                return _fail(failed, errc::syntax, _i, "a line break in a string (a backslash before it continues the line)");
            }
            if (c == '"') {
                _out += "\\\"";
                ++_i;
                _sync();
                continue;
            }
            if (uint8_t(c) < 0x20) {
                _escape_point(uint8_t(c));
                ++_i;
                _sync();
                continue;
            }
            if (c != '\\') {
                _out += c;   // the other quote
                ++_i;
                continue;
            }
            // an escape
            if (_i + 1 >= n) {
                return _fail(failed, errc::unexpected_end, n, "unexpected end of input inside a string");
            }
            const char e = _in[_i + 1];
            switch (e) {
                case 'b':
                case 'f':
                case 'n':
                case 'r':
                case 't':
                case '"':
                case '\\':
                case '/':
                    _out += '\\';
                    _out += e;
                    _i += 2;
                    continue;
                case '\'':
                    _out += '\'';
                    _i += 2;
                    _sync();
                    continue;
                case 'v':
                    _escape_point(0x0B);
                    _i += 2;
                    _sync();
                    continue;
                case '0':
                    if (_i + 2 < n && _in[_i + 2] >= '0' && _in[_i + 2] <= '9') {
                        return _fail(failed, errc::invalid_escape, _i, "invalid escape sequence in a string: \\0 before a digit");
                    }
                    _escape_point(0);
                    _i += 2;
                    _sync();
                    continue;
                case 'x':
                    if (_i + 3 >= n || !_hex(_in[_i + 2]) || !_hex(_in[_i + 3])) {
                        return _fail(failed, errc::invalid_escape, _i, "invalid escape sequence in a string: \\x needs two hexadecimal digits");
                    }
                    _out += "\\u00";
                    _out += _in[_i + 2];
                    _out += _in[_i + 3];
                    _i += 4;
                    _sync();
                    continue;
                case 'u':
                    // as JSON has it: the strict parser checks the digits
                    _out += "\\u";
                    _i += 2;
                    continue;
                case '\n':
                    _i += 2;
                    _sync();
                    continue;
                case '\r':
                    _i += _i + 2 < n && _in[_i + 2] == '\n' ? 3 : 2;
                    _sync();
                    continue;
                default:
                    break;
            }
            if (e >= '1' && e <= '9') {
                return _fail(failed, errc::invalid_escape, _i, "invalid escape sequence in a string: \\" + std::string(1, e));
            }
            if (_line_separator(_i + 1)) {
                _i += 4;   // a continuation by U+2028 or U+2029
                _sync();
                continue;
            }
            // any other character escaped is the character
            ++_i;
            _sync();
            (void)start;
        }
    }

    bool JsonRelaxer::_identifier_point(char32_t u, bool first) noexcept {
        if (u == '$' || u == '_' || sgcl::txt::detail::in_set(u, sgcl::txt::detail::identifier_tables::XidStart)) {
            return true;
        }
        return !first && (sgcl::txt::detail::in_set(u, sgcl::txt::detail::identifier_tables::XidContinue) || u == 0x200C || u == 0x200D);
    }

    bool JsonRelaxer::_identifier_key() {
        const size_t n = _in.size();
        size_t j = _i;
        bool first = true;
        while (j < n) {
            const char c = _in[j];
            if (c == '$' || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (!first && c >= '0' && c <= '9')) {
                ++j;
            } else if (c == '\\' && j + 5 < n && _in[j + 1] == 'u' && _hex(_in[j + 2]) && _hex(_in[j + 3]) && _hex(_in[j + 4]) && _hex(_in[j + 5])) {
                char32_t u = 0;
                for (size_t h = 2; h < 6; ++h) {
                    const char x = _in[j + h];
                    u = u * 16 + char32_t(x <= '9' ? x - '0' : (x | 32) - 'a' + 10);
                }
                if (!_identifier_point(u, first)) {
                    break;
                }
                j += 6;
            } else if (uint8_t(c) >= 0x80) {
                int len = 0;
                const char32_t u = _point(j, len);
                const bool ok = len > 0 && (sgcl::txt::detail::in_set(u, sgcl::txt::detail::identifier_tables::XidStart)
                    || (!first && (sgcl::txt::detail::in_set(u, sgcl::txt::detail::identifier_tables::XidContinue) || u == 0x200C || u == 0x200D)));
                if (!ok) {
                    break;
                }
                j += size_t(len);
            } else {
                break;
            }
            first = false;
        }
        if (j == _i) {
            return false;
        }
        _out += '"';
        _out.append(_in.substr(_i, j - _i));
        _out += '"';
        _i = j;
        _sync();
        return true;
    }

    bool JsonRelaxer::_number(error& failed) {
        const size_t start = _i;
        // a number right after a number, a word or a point: "1+2",
        // "0x1.5", "1Infinity" are each two numbers, which the
        // translation would join into one ("12", "10.5", "11e400").
        // Strings never come here, and a comment leaves a space
        if (!_out.empty()) {
            const char b = _out.back();
            if ((b >= '0' && b <= '9') || ((b | 32) >= 'a' && (b | 32) <= 'z') || b == '.') {
                return _fail(failed, errc::syntax, _i, "a number right after a number");
            }
        }
        bool negative = false;
        if (_in[_i] == '+' || _in[_i] == '-') {
            const char next = _i + 1 < _in.size() ? _in[_i + 1] : '\0';
            if (!((next >= '0' && next <= '9') || next == '.' || next == 'I' || next == 'N')) {
                // a sign before no number: the strict parser says so
                _out += _in[_i];
                ++_i;
                return true;
            }
            negative = _in[_i] == '-';
            ++_i;
        }
        const std::string_view rest = _in.substr(_i);
        if (rest.starts_with("Infinity")) {
            _out += negative ? "-1e400" : "1e400";
            _i += 8;
            _sync();
            return true;
        }
        if (rest.starts_with("NaN")) {
            _out.append(Json5NaN);
            _i += 3;
            _sync();
            return true;
        }
        if (negative) {
            _out += '-';
        }
        if (rest.size() >= 2 && rest[0] == '0' && (rest[1] == 'x' || rest[1] == 'X')) {
            size_t j = 2;
            uint64_t v = 0;
            bool over = false;
            while (j < rest.size() && _hex(rest[j])) {
                const char h = rest[j];
                const uint64_t d = uint64_t(h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10);
                over |= v >> 60 != 0;
                v = v << 4 | d;
                ++j;
            }
            if (j == 2) {
                return _fail(failed, errc::syntax, start, "a hexadecimal number without its digits");
            }
            if (over) {
                return _fail(failed, errc::out_of_range, start, "a hexadecimal number past 64 bits");
            }
            char buf[24];
            auto r = std::to_chars(buf, buf + sizeof buf, v);
            _out.append(buf, size_t(r.ptr - buf));
            _i += j;
            _sync();
            return true;
        }
        // decimal: the digits before a point, the point and the digits
        // after it, an exponent, each as the text has them
        size_t j = 0;
        while (j < rest.size() && rest[j] >= '0' && rest[j] <= '9') {
            ++j;
        }
        const size_t whole = j;
        if (whole == 0 && (rest.empty() || rest[0] != '.')) {
            // I or N that is no Infinity or NaN: the strict parser's
            _out += _in[_i];
            ++_i;
            _sync();
            return true;
        }
        if (whole == 0) {
            _out += '0';
        }
        _out.append(rest.substr(0, whole));
        if (j < rest.size() && rest[j] == '.') {
            ++j;
            size_t f = j;
            while (j < rest.size() && rest[j] >= '0' && rest[j] <= '9') {
                ++j;
            }
            if (f == j && whole == 0) {
                return _fail(failed, errc::syntax, start, "a number without digits");
            }
            _out += '.';
            _out.append(rest.substr(f, j - f));
            if (f == j) {
                _out += '0';
            }
        }
        if (j < rest.size() && (rest[j] == 'e' || rest[j] == 'E')) {
            size_t e = j++;
            if (j < rest.size() && (rest[j] == '+' || rest[j] == '-')) {
                ++j;
            }
            while (j < rest.size() && rest[j] >= '0' && rest[j] <= '9') {
                ++j;
            }
            _out.append(rest.substr(e, j - e));
        }
        _i += j;
        _sync();
        return true;
    }
}

namespace sgcl::inline v1::encoding::detail {
    bool JsonRelaxer::_fail(error& failed, errc code, size_t at, const std::string& words) {
        failed = error(code, at, string(words));
        return false;
    }

    bool json_relax(std::string_view in, const JsonRelaxedMode& mode, std::string& out, JsonOffsetMap& map, error& failed) {
        JsonRelaxer r(in, mode, out, map);
        return r.run(failed);
    }

    error json_relaxed_error(error e, const JsonOffsetMap& map, string_view text) noexcept {
        ErrorAccess::move_to(e, map.to_text(e.offset()));
        e.locate(text);
        return e;
    }
}
