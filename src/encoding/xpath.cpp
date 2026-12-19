//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/xpath.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/detail/xml_c14n.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>

#include <sgcl/encoding/xpath.h>
#include <cmath>
#include <charconv>
#include <unordered_map>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        std::string xp_number_text(double d) {
            if (std::isnan(d)) {
                return "NaN";
            }
            if (std::isinf(d)) {
                return d > 0 ? "Infinity" : "-Infinity";
            }
            if (d == 0) {
                return "0";
            }
            char buf[64];
            auto r = std::to_chars(buf, buf + sizeof buf, d, std::chars_format::scientific);
            std::string_view s(buf, size_t(r.ptr - buf));
            bool negative = s[0] == '-';
            if (negative) {
                s.remove_prefix(1);
            }
            const size_t e = s.find('e');
            std::string digits;
            for (char c : s.substr(0, e)) {
                if (c != '.') {
                    digits += c;
                }
            }
            int exp = 0;
            std::from_chars(s.data() + e + 1 + (s[e + 1] == '+'), s.data() + s.size(), exp);
            while (digits.size() > 1 && digits.back() == '0') {
                digits.pop_back();
            }
            // the point after digit exp + 1
            std::string out = negative ? "-" : "";
            const int point = exp + 1;
            if (point <= 0) {
                out += "0.";
                out.append(size_t(-point), '0');
                out += digits;
            } else if (size_t(point) >= digits.size()) {
                out += digits;
                out.append(size_t(point) - digits.size(), '0');
            } else {
                out += digits.substr(0, size_t(point));
                out += '.';
                out += digits.substr(size_t(point));
            }
            return out;
        }

        double xp_string_number(std::string_view s) noexcept {
            auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
            while (!s.empty() && blank(s.front())) {
                s.remove_prefix(1);
            }
            while (!s.empty() && blank(s.back())) {
                s.remove_suffix(1);
            }
            size_t i = 0;
            if (i < s.size() && s[i] == '-') {
                ++i;
            }
            size_t digits = 0;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                ++i;
                ++digits;
            }
            if (i < s.size() && s[i] == '.') {
                ++i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    ++i;
                    ++digits;
                }
            }
            if (!digits || i != s.size()) {
                return std::numeric_limits<double>::quiet_NaN();
            }
            std::string t(s);
            if (t[0] == '-' && t.size() > 1 && t[1] == '.') {
                t.insert(1, "0");
            } else if (t[0] == '.') {
                t.insert(0, "0");
            }
            if (t.back() == '.') {
                t += '0';
            }
            double v = 0;
            auto r = std::from_chars(t.data(), t.data() + t.size(), v);
            if (r.ec == std::errc::result_out_of_range) {
                // a Number has no exponent: out of range above when a digit
                // before the point is not 0, below (0) when none is
                // ("0.000…1" is 0, not Infinity: the audit's enc-text 18)
                const bool negative = t[0] == '-';
                const size_t point = std::min(t.find('.'), t.size());
                bool large = false;
                for (size_t k = negative ? 1 : 0; k < point; ++k) {
                    large = large || t[k] != '0';
                }
                if (!large) {
                    return negative ? -0.0 : 0.0;
                }
                return negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
            }
            return v;
        }

        std::vector<std::string_view> xp_points(std::string_view s) {
            std::vector<std::string_view> out;
            for (size_t i = 0; i < s.size();) {
                size_t n = 1;
                const uint8_t b = uint8_t(s[i]);
                n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
                n = std::min(n, s.size() - i);
                out.push_back(s.substr(i, n));
                i += n;
            }
            return out;
        }

        size_t xp_find(std::string_view a, std::string_view b) {
            if (b.size() <= 32) {
                return a.find(b);
            }
            if (b.size() > a.size()) {
                return std::string_view::npos;
            }
            std::vector<uint32_t> fail(b.size(), 0);   // the longest proper border of b[0, k]
            for (size_t k = 1, m = 0; k < b.size(); ++k) {
                while (m && b[k] != b[m]) {
                    m = fail[m - 1];
                }
                m += b[k] == b[m];
                fail[k] = uint32_t(m);
            }
            for (size_t i = 0, m = 0; i < a.size(); ++i) {
                while (m && a[i] != b[m]) {
                    m = fail[m - 1];
                }
                m += a[i] == b[m];
                if (m == b.size()) {
                    return i + 1 - m;
                }
            }
            return std::string_view::npos;
        }

        size_t xp_point_size(std::string_view s, size_t i) noexcept {
            const uint8_t b = uint8_t(s[i]);
            const size_t n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
            return std::min(n, s.size() - i);
        }

        size_t xp_length(std::string_view s) noexcept {
            size_t n = 0;
            for (char c : s) {
                n += (uint8_t(c) & 0xC0) != 0x80;
            }
            return n;
        }

        double xp_round(double d) noexcept {
            if (std::isnan(d) || std::isinf(d) || d == 0) {
                return d;
            }
            if (d < 0 && d >= -0.5) {
                return -0.0;
            }
            const double f = std::floor(d);
            return d - f >= 0.5 ? f + 1 : f;
        }

        size_t XPathParser::_ncname(size_t i) const noexcept {
            if (i >= _e.size() || !_name_start(_e[i])) {
                return i;
            }
            ++i;
            while (i < _e.size() && _name_char(_e[i])) {
                ++i;
            }
            return i;
        }

        bool XPathParser::_operator_position() const noexcept {
            if (!_has_prev) {
                return false;
            }
            switch (_prev) {
                case Tok::at:
                case Tok::colons:
                case Tok::lparen:
                case Tok::lbracket:
                case Tok::comma:
                case Tok::op_name:
                case Tok::multiply:
                case Tok::slash:
                case Tok::slashslash:
                case Tok::pipe:
                case Tok::plus:
                case Tok::minus:
                case Tok::eq:
                case Tok::ne:
                case Tok::lt:
                case Tok::le:
                case Tok::gt:
                case Tok::ge:
                    return false;
                default:
                    return true;
            }
        }

        size_t XPathParser::_skip_space(size_t i) const noexcept {
            while (i < _e.size() && (_e[i] == ' ' || _e[i] == '\t' || _e[i] == '\n' || _e[i] == '\r')) {
                ++i;
            }
            return i;
        }

        bool XPathParser::_lex(error& failed) {
            size_t& i = _i;
            const size_t n = _e.size();
            {
                i = _skip_space(i);
                if (i >= n) {
                    _end = true;
                    return true;
                }
                const size_t at = i;
                const char c = _e[i];
                auto push = [&](Tok k, size_t len) {
                    _tok = Token{k, at, _e.substr(at, len)};
                    i = at + len;
                };
                switch (c) {
                    case '(': push(Tok::lparen, 1); return _lexed();
                    case ')': push(Tok::rparen, 1); return _lexed();
                    case '[': push(Tok::lbracket, 1); return _lexed();
                    case ']': push(Tok::rbracket, 1); return _lexed();
                    case '@': push(Tok::at, 1); return _lexed();
                    case ',': push(Tok::comma, 1); return _lexed();
                    case '|': push(Tok::pipe, 1); return _lexed();
                    case '+': push(Tok::plus, 1); return _lexed();
                    case '-': push(Tok::minus, 1); return _lexed();
                    case '=': push(Tok::eq, 1); return _lexed();
                    case '/':
                        push(i + 1 < n && _e[i + 1] == '/' ? Tok::slashslash : Tok::slash, i + 1 < n && _e[i + 1] == '/' ? 2 : 1);
                        return _lexed();
                    case '!':
                        if (i + 1 < n && _e[i + 1] == '=') {
                            push(Tok::ne, 2);
                            return _lexed();
                        }
                        return _fail(failed, at, "'!' without '='");
                    case '<':
                        push(i + 1 < n && _e[i + 1] == '=' ? Tok::le : Tok::lt, i + 1 < n && _e[i + 1] == '=' ? 2 : 1);
                        return _lexed();
                    case '>':
                        push(i + 1 < n && _e[i + 1] == '=' ? Tok::ge : Tok::gt, i + 1 < n && _e[i + 1] == '=' ? 2 : 1);
                        return _lexed();
                    case ':':
                        if (i + 1 < n && _e[i + 1] == ':') {
                            push(Tok::colons, 2);
                            return _lexed();
                        }
                        return _fail(failed, at, "a ':' that is no '::' and joins no prefix to a name");
                    case '"':
                    case '\'': {
                        const size_t close = _e.find(c, i + 1);
                        if (close == std::string_view::npos) {
                            failed = error(errc::unexpected_end, n, string("a literal without its closing quote"));
                            return false;
                        }
                        _tok = Token{Tok::literal, at, _e.substr(i + 1, close - i - 1)};
                        i = close + 1;
                        return _lexed();
                    }
                    case '$': {
                        return _fail(failed, at, "a variable: nothing binds variables here");
                    }
                    case '*':
                        if (_operator_position()) {
                            push(Tok::multiply, 1);
                        } else {
                            push(Tok::name_test, 1);
                        }
                        return _lexed();
                    default:
                        break;
                }
                if (c == '.' || (c >= '0' && c <= '9')) {
                    if (c == '.' && !(i + 1 < n && _e[i + 1] >= '0' && _e[i + 1] <= '9')) {
                        if (i + 1 < n && _e[i + 1] == '.') {
                            push(Tok::dotdot, 2);
                        } else {
                            push(Tok::dot, 1);
                        }
                        return _lexed();
                    }
                    size_t j = i;
                    while (j < n && _e[j] >= '0' && _e[j] <= '9') {
                        ++j;
                    }
                    if (j < n && _e[j] == '.') {
                        ++j;
                        while (j < n && _e[j] >= '0' && _e[j] <= '9') {
                            ++j;
                        }
                    }
                    _tok = Token{Tok::number, at, _e.substr(i, j - i)};
                    _tok.number = xp_string_number(_tok.text);
                    i = j;
                    return _lexed();
                }
                if (!_name_start(c)) {
                    return _fail(failed, at, "a character no token starts with");
                }
                // a name: NCName, NCName:*, NCName:NCName
                size_t j = _ncname(i);
                if (_operator_position()) {
                    std::string_view w = _e.substr(i, j - i);
                    if (w == "and" || w == "or" || w == "mod" || w == "div") {
                        push(Tok::op_name, j - i);
                        return _lexed();
                    }
                    return _fail(failed, at, "expected an operator (and, or, mod, div)");
                }
                bool prefixed = false;
                if (j + 1 < n && _e[j] == ':' && _e[j + 1] != ':') {
                    if (_e[j + 1] == '*') {
                        _tok = Token{Tok::name_test, at, _e.substr(i, j + 2 - i)};
                        i = j + 2;
                        return _lexed();
                    }
                    const size_t k = _ncname(j + 1);
                    if (k == j + 1) {
                        return _fail(failed, j, "a prefix without its local name");
                    }
                    j = k;
                    prefixed = true;
                }
                const std::string_view name = _e.substr(i, j - i);
                const size_t after = _skip_space(j);
                if (!prefixed && after + 1 < n && _e[after] == ':' && _e[after + 1] == ':') {
                    _tok = Token{Tok::axis_name, at, name};
                    i = j;
                    return _lexed();
                }
                if (after < n && _e[after] == '(') {
                    const bool node_type = !prefixed && (name == "comment" || name == "text" || name == "processing-instruction" || name == "node");
                    _tok = Token{node_type ? Tok::node_type : Tok::function_name, at, name};
                    i = j;
                    return _lexed();
                }
                _tok = Token{Tok::name_test, at, name};
                i = j;
                return _lexed();
            }
        }

        bool XPathParser::_expect(Tok k, const char* what, error& failed) {
            if (!_is(k)) {
                if (_end) {
                    failed = error(errc::unexpected_end, _e.size(), string(std::string("unexpected end of the expression, expected ") + what));
                    return false;
                }
                return _fail(failed, _here(), std::string("expected ") + what);
            }
            _next();
            return true;
        }

        void XPathParser::_pop() noexcept {
            if (_kinds.back() == Kind::path) {
                _paths.pop_back();
            } else {
                _fns.pop_back();
            }
            _kinds.pop_back();
        }

        bool XPathParser::_expression(error& failed) {
            _fragment = 0;
            Next next = Next::operand;
            for (;;) {
                switch (next) {
                    case Next::operand:
                        _operand();
                        next = Next::resume;
                        break;
                    case Next::resume:
                        if (!(_kinds.back() == Kind::function ? _argument(next, failed) : _path(next, failed))) {
                            return false;
                        }
                        break;
                    case Next::after: {
                        bool end = false;
                        if (!_after(next, end, failed)) {
                            return false;
                        }
                        if (end) {
                            return true;
                        }
                        break;
                    }
                }
            }
        }

        void XPathParser::_begin(Mark mark, size_t at) {
            Op o;
            o.code = mark;
            if (mark == Mark::predicate) {
                // the code is written where it is read: the fragment
                // around jumps past the predicate's
                _emit(XpOp::jump);
                o.lo = _fragment;
                _fragment = uint32_t(_d.code.size());
            } else {
                o.lo = _lo(at);
                o.hi = _hi(at);
            }
            _ops.push_back(o);
            _after_pipe = false;
        }

        void XPathParser::_emit(XpOp op, uint32_t arg, XpFn fn) {
            XpCode c;
            c.op = op;
            c.fn = fn;
            c.arg = arg;
            _d.code.push_back(c);
        }

        uint32_t XPathParser::_finish(uint32_t from, XpType type) {
            XpFragment f;
            f.begin = from;
            f.end = uint32_t(_d.code.size());
            f.type = type;
            const XpCode* own[2] = {nullptr, nullptr};
            size_t n = 0;
            for (size_t k = from; k < f.end;) {
                const XpCode& c = _d.code[k];
                if (c.op == XpOp::jump) {
                    k = from + c.arg;
                    continue;
                }
                // position() or last() in its own context: the ones of
                // the predicates inside it are theirs, code of their own
                f.positional = f.positional || (c.op == XpOp::function && (c.fn == XpFn::position || c.fn == XpFn::last));
                if (n < 2) {
                    own[n] = &c;
                }
                ++n;
                ++k;
            }
            if (n == 1 && own[0]->op == XpOp::number) {
                f.is_number = true;
                f.number = own[0]->arg;
            }
            if (n == 2 && own[0]->op == XpOp::start && own[1]->op == XpOp::steps && _d.steps[_d.paths[own[1]->arg].last].position_free) {
                f.path = int32_t(own[1]->arg);
            }
            _d.fragments.push_back(f);
            return uint32_t(_d.fragments.size() - 1);
        }

        void XPathParser::_operand() {
            const bool after_pipe = _after_pipe;
            _after_pipe = false;
            if (!after_pipe) {
                while (_is(Tok::minus)) {
                    _next();
                    Op o;
                    o.code = uint8_t(XpOp::neg);
                    o.precedence = 7;
                    _ops.push_back(o);
                }
            }
            _kinds.push_back(Kind::path);
            _paths.emplace_back();
        }

        bool XPathParser::_binary(XpOp& op, uint8_t& precedence) const noexcept {
            if (_end) {
                return false;
            }
            const Token& t = _tok;
            switch (t.kind) {
                case Tok::op_name:
                    if (t.text == "or") {
                        op = XpOp::or_jump;
                        precedence = 1;
                    } else if (t.text == "and") {
                        op = XpOp::and_jump;
                        precedence = 2;
                    } else if (t.text == "div") {
                        op = XpOp::div;
                        precedence = 6;
                    } else if (t.text == "mod") {
                        op = XpOp::mod;
                        precedence = 6;
                    } else {
                        return false;
                    }
                    return true;
                case Tok::eq: op = XpOp::eq; precedence = 3; return true;
                case Tok::ne: op = XpOp::ne; precedence = 3; return true;
                case Tok::lt: op = XpOp::lt; precedence = 4; return true;
                case Tok::le: op = XpOp::le; precedence = 4; return true;
                case Tok::gt: op = XpOp::gt; precedence = 4; return true;
                case Tok::ge: op = XpOp::ge; precedence = 4; return true;
                case Tok::plus: op = XpOp::add; precedence = 5; return true;
                case Tok::minus: op = XpOp::sub; precedence = 5; return true;
                case Tok::multiply: op = XpOp::mul; precedence = 6; return true;
                case Tok::pipe: op = XpOp::union_; precedence = 8; return true;
                default: return false;
            }
        }

        bool XPathParser::_reduce(uint8_t precedence, error& failed) {
            // a mark (precedence 0) is never written: the expression in it ends first
            precedence = std::max<uint8_t>(precedence, 1);
            while (!_ops.empty() && _ops.back().precedence >= precedence) {
                const Op o = _ops.back();
                _ops.pop_back();
                if (o.op() == XpOp::neg) {
                    _emit(XpOp::neg);
                    _operands.back().type = XpType::number;
                    continue;
                }
                const Operand b = _operands.back();
                _operands.pop_back();
                Operand& a = _operands.back();
                switch (o.op()) {
                    case XpOp::union_:
                        if (a.type != XpType::nodes) {
                            return _fail(failed, a.at(), "'|' of something that is no node-set");
                        }
                        if (b.type != XpType::nodes) {
                            return _fail(failed, o.at(), "'|' of something that is no node-set");
                        }
                        _emit(XpOp::union_);
                        break;
                    case XpOp::or_jump:
                    case XpOp::and_jump:
                        // the right operand's boolean; the jump of a left
                        // one that decides lands after it
                        _emit(XpOp::boolean);
                        _d.code[o.lo].arg = uint32_t(_d.code.size() - _fragment);
                        a.type = XpType::boolean;
                        break;
                    case XpOp::eq:
                    case XpOp::ne:
                    case XpOp::lt:
                    case XpOp::le:
                    case XpOp::gt:
                    case XpOp::ge:
                        _emit(o.op());
                        a.type = XpType::boolean;
                        break;
                    default:
                        _emit(o.op());
                        a.type = XpType::number;
                        break;
                }
            }
            return true;
        }

        bool XPathParser::_after(Next& next, bool& end, error& failed) {
            XpOp op;
            uint8_t precedence;
            if (_binary(op, precedence)) {
                if (!_reduce(precedence, failed)) {
                    return false;
                }
                Op o;
                o.code = uint8_t(op);
                o.precedence = precedence;
                if (op == XpOp::or_jump || op == XpOp::and_jump) {
                    o.lo = uint32_t(_d.code.size());
                    _emit(op);
                } else {
                    o.lo = _lo(_tok.at);
                    o.hi = _hi(_tok.at);
                }
                _ops.push_back(o);
                _next();
                _after_pipe = op == XpOp::union_;
                next = Next::operand;
                return true;
            }
            if (!_reduce(0, failed)) {
                return false;
            }
            const Operand v = _operands.back();
            _operands.pop_back();
            if (_ops.empty()) {
                // the whole expression
                if (!_end) {
                    return _fail(failed, _tok.at, "expected an operator or the end of the expression");
                }
                _d.top = _finish(0, v.type);
                end = true;
                return true;
            }
            const Op mark = _ops.back();
            _ops.pop_back();
            switch (mark.code) {
                case Mark::paren: {
                    if (!_expect(Tok::rparen, "')'", failed)) {
                        return false;
                    }
                    // the primary: a filter when predicates or steps
                    // follow, else the operand as it is
                    if (_is(Tok::lbracket) || _is(Tok::slash) || _is(Tok::slashslash)) {
                        _kinds.push_back(Kind::path);
                        PathFrame& p = _paths.emplace_back();
                        p.at_lo = mark.lo;
                        p.at_hi = mark.hi;
                        p.filter = true;
                        p.type = v.type;
                        p.state = PathState::filter_tail;
                        break;
                    }
                    _operands.push_back(_operand_at(v.type, mark.at()));
                    next = Next::after;
                    return true;
                }
                case Mark::predicate: {
                    if (!_expect(Tok::rbracket, "']'", failed)) {
                        return false;
                    }
                    const uint32_t fragment = _finish(_fragment, v.type);
                    _d.code[_fragment - 1].arg = uint32_t(_d.code.size() - mark.lo);   // the jump of the fragment around past it
                    _fragment = mark.lo;
                    _paths.back().delivered = fragment;
                    break;
                }
                default:   // an argument
                    _fns.back().type = v.type;
                    break;
            }
            next = Next::resume;
            return true;
        }

        bool XPathParser::_argument(Next& next, error& failed) {
            FnFrame& f = _fns.back();
            const FnDef& def = *f.def;
            if (def.nodes_arg && f.args == 0 && f.type != XpType::nodes) {
                return _fail(failed, f.arg_at, std::string(def.name) + "() of something that is no node-set");
            }
            ++f.args;
            if (_is(Tok::comma)) {
                _next();
                f.arg_at = _here();
                _begin(Mark::argument);
                next = Next::operand;
                return true;
            }
            if (!_expect(Tok::rparen, "')'", failed)) {
                return false;
            }
            if (f.args < def.min || f.args > def.max) {
                return _fail(failed, f.name_at, std::string(def.name) + "() of " + std::to_string(f.args) + " arguments");
            }
            _emit(XpOp::function, f.args, def.fn);
            _pop();
            PathFrame& p = _paths.back();
            p.type = def.type;
            p.state = PathState::filter_tail;
            next = Next::resume;
            return true;
        }

        bool XPathParser::_function(PathFrame& f, Next& next, bool& suspended, error& failed) {
            const Token name = _tok;   // the parser moves on
            const FnDef* def = nullptr;
            for (const FnDef& d : Fns) {
                if (d.name == name.text) {
                    def = &d;
                }
            }
            if (!def) {
                return _fail(failed, name.at, "a function XPath 1.0's core library has not");
            }
            _next();
            if (!_expect(Tok::lparen, "'('", failed)) {
                return false;
            }
            if (!_is(Tok::rparen)) {
                f.state = PathState::primary;
                _kinds.push_back(Kind::function);
                FnFrame& fn = _fns.emplace_back();
                fn.def = def;
                fn.name_at = name.at;
                fn.arg_at = _here();
                _begin(Mark::argument);
                next = Next::operand;
                suspended = true;
                return true;
            }
            if (!_expect(Tok::rparen, "')'", failed)) {
                return false;
            }
            if (def->min > 0) {
                return _fail(failed, name.at, std::string(def->name) + "() of 0 arguments");
            }
            _emit(XpOp::function, 0, def->fn);
            f.type = def->type;
            f.state = PathState::filter_tail;
            return true;
        }

        bool XPathParser::_path(Next& next, error& failed) {
            PathFrame& f = _paths.back();   // _paths is not pushed while it is held
            for (;;) {
                switch (f.state) {
                    case PathState::start: {
                        if (_end) {
                            failed = error(errc::unexpected_end, _e.size(), string("unexpected end of the expression, expected a value"));
                            return false;
                        }
                        f.set_at(_here());
                        const Token& t = _tok;
                        if (t.kind == Tok::literal || t.kind == Tok::number || t.kind == Tok::function_name || t.kind == Tok::lparen) {
                            f.filter = true;
                            if (t.kind == Tok::literal) {
                                _d.literals.emplace_back(string(t.text));
                                _emit(XpOp::literal, uint32_t(_d.literals.size() - 1));
                                f.type = XpType::string;
                                _next();
                                f.state = PathState::filter_tail;
                            } else if (t.kind == Tok::number) {
                                _d.numbers.push_back(t.number);
                                _emit(XpOp::number, uint32_t(_d.numbers.size() - 1));
                                f.type = XpType::number;
                                _next();
                                f.state = PathState::filter_tail;
                            } else if (t.kind == Tok::lparen) {
                                // a mark on _ops while the expression in
                                // it is read; a frame again after ')' if
                                // predicates or steps follow
                                const size_t at = f.at();
                                _next();
                                _pop();
                                _begin(Mark::paren, at);
                                next = Next::operand;
                                return true;
                            } else {
                                bool suspended = false;
                                if (!_function(f, next, suspended, failed)) {
                                    return false;
                                }
                                if (suspended) {
                                    return true;
                                }
                            }
                            continue;
                        }
                        f.first = true;
                        if (t.kind == Tok::slash) {
                            f.absolute = true;
                            _next();
                            // '/' alone, or '/' and a relative path
                            f.state = !_end && _step_starts() ? PathState::relative : PathState::done;
                            continue;
                        }
                        if (t.kind == Tok::slashslash) {
                            f.absolute = true;
                            f.separator = true;
                            f.state = PathState::relative;
                            continue;
                        }
                        if (!_step_starts()) {
                            return _fail(failed, _here(), "expected a value: a path, a literal, a number, a function or '('");
                        }
                        f.state = PathState::relative;
                        continue;
                    }
                    case PathState::primary:
                        // the expression in ( ) or the function gives it
                        // its type; nothing to do until then
                        return true;
                    case PathState::filter_tail:
                        if (_is(Tok::lbracket)) {
                            if (f.type != XpType::nodes) {
                                return _fail(failed, f.at(), "a predicate of something that is no node-set");
                            }
                            _next();
                            f.state = PathState::filter_pred;
                            _begin(Mark::predicate);
                            next = Next::operand;
                            return true;
                        }
                        if (_is(Tok::slash) || _is(Tok::slashslash)) {
                            if (f.type != XpType::nodes) {
                                return _fail(failed, f.at(), "'/' after something that is no node-set");
                            }
                            f.separator = true;
                            f.first = true;
                            f.state = PathState::relative;
                            continue;
                        }
                        f.state = PathState::done;
                        continue;
                    case PathState::filter_pred:
                        // in document order: a filter's axis is the child axis
                        _emit(XpOp::predicate, f.delivered);
                        f.state = PathState::filter_tail;
                        continue;
                    case PathState::relative:
                        // steps separated by / and //; with `separator`
                        // the first comes after one (a filter's, //'s)
                        if (f.separator || !f.first) {
                            if (_is(Tok::slashslash)) {
                                XpStep& any = _new_step(f);
                                any.axis = XpAxis::descendant_or_self;
                                any.test = XpTest::node;
                                any.predicates_at = uint32_t(_d.predicates.size());
                                _next();
                            } else if (_is(Tok::slash)) {
                                _next();
                            } else {
                                f.state = PathState::done;
                                continue;
                            }
                        }
                        {
                            bool abbreviated = false;
                            if (!_step(_new_step(f), abbreviated, failed)) {
                                return false;
                            }
                            f.abbreviated = abbreviated;
                        }
                        _d.steps[f.tail].predicates_at = uint32_t(_preds.size());   // on _preds while it is read
                        f.state = PathState::step_preds;
                        continue;
                    case PathState::step_preds:
                        if (!f.abbreviated && _is(Tok::lbracket)) {
                            _next();
                            f.state = PathState::step_pred;
                            _begin(Mark::predicate);
                            next = Next::operand;
                            return true;
                        }
                        {
                            // the step read: its predicates, over the
                            // ones of the paths inside them, to the
                            // data's list, together
                            XpStep& step = _d.steps[f.tail];
                            const uint32_t from = step.predicates_at;
                            step.predicates_at = uint32_t(_d.predicates.size());
                            _d.predicates.insert(_d.predicates.end(), _preds.begin() + from, _preds.end());
                            _preds.resize(from);
                            f.predicated = f.predicated || step.predicates_count;
                        }
                        if (!_is(Tok::slash) && !_is(Tok::slashslash)) {
                            f.state = PathState::done;
                            continue;
                        }
                        f.first = false;
                        f.state = PathState::relative;
                        continue;
                    case PathState::step_pred: {
                        const uint32_t p = f.delivered;
                        const XpFragment& x = _d.fragments[p];
                        XpStep& step = _d.steps[f.tail];
                        _preds.push_back(p);
                        ++step.predicates_count;
                        const bool alone = x.type != XpType::number && !x.positional;
                        if (step.position_free && alone) {
                            ++step.node_predicates;
                        }
                        step.position_free = step.position_free && alone;
                        f.state = PathState::step_preds;
                        continue;
                    }
                    case PathState::done: {
                        const Operand v = _operand_at(f.filter ? f.type : XpType::nodes, f.at());
                        if (!f.filter) {
                            _emit(XpOp::start, f.absolute ? 1 : 0);
                        }
                        if (f.head != UINT32_MAX) {
                            XpPath& path = _d.paths.emplace_back();
                            path.absolute = f.absolute;
                            path.predicates = f.predicated;
                            path.first = f.head;
                            path.last = f.tail;
                            _emit(XpOp::steps, uint32_t(_d.paths.size() - 1));
                        }
                        _pop();
                        _operands.push_back(v);
                        next = Next::after;
                        return true;
                    }
                }
            }
        }

        auto XPathParser::_new_step(PathFrame& f) -> XpStep& {
            const uint32_t at = uint32_t(_d.steps.size());
            if (f.head == UINT32_MAX) {
                f.head = at;
            } else {
                _d.steps[f.tail].next = at;
            }
            f.tail = at;
            return _d.steps.emplace_back();
        }

        bool XPathParser::_step_starts() const noexcept {
            if (_end) {
                return false;
            }
            switch (_tok.kind) {
                case Tok::dot:
                case Tok::dotdot:
                case Tok::at:
                case Tok::name_test:
                case Tok::node_type:
                case Tok::axis_name:
                    return true;
                default:
                    return false;
            }
        }

        bool XPathParser::_step(XpStep& s, bool& abbreviated, error& failed) {
            if (_end) {
                failed = error(errc::unexpected_end, _e.size(), string("unexpected end of the expression, expected a step"));
                return false;
            }
            abbreviated = _is(Tok::dot) || _is(Tok::dotdot);
            if (_is(Tok::dot)) {
                _next();
                s.axis = XpAxis::self;
                s.test = XpTest::node;
                return true;
            }
            if (_is(Tok::dotdot)) {
                _next();
                s.axis = XpAxis::parent;
                s.test = XpTest::node;
                return true;
            }
            if (_is(Tok::at)) {
                _next();
                s.axis = XpAxis::attribute;
            } else if (_is(Tok::axis_name)) {
                static constexpr pair<std::string_view, XpAxis> Axes[] = {
                    {"ancestor", XpAxis::ancestor}, {"ancestor-or-self", XpAxis::ancestor_or_self}, {"attribute", XpAxis::attribute},
                    {"child", XpAxis::child}, {"descendant", XpAxis::descendant}, {"descendant-or-self", XpAxis::descendant_or_self},
                    {"following", XpAxis::following}, {"following-sibling", XpAxis::following_sibling}, {"namespace", XpAxis::namespace_},
                    {"parent", XpAxis::parent}, {"preceding", XpAxis::preceding}, {"preceding-sibling", XpAxis::preceding_sibling},
                    {"self", XpAxis::self},
                };
                bool found = false;
                for (auto& [name, axis] : Axes) {
                    if (name == _tok.text) {
                        s.axis = axis;
                        found = true;
                    }
                }
                if (!found) {
                    return _fail(failed, _here(), "an axis XPath 1.0 has not");
                }
                if (s.axis == XpAxis::namespace_) {
                    _d.namespaces = true;
                }
                _next();
                if (!_expect(Tok::colons, "'::'", failed)) {
                    return false;
                }
            } else {
                s.axis = XpAxis::child;
            }
            if (_is(Tok::node_type)) {
                const std::string_view t = _tok.text;
                s.test = t == "node" ? XpTest::node : t == "text" ? XpTest::text : t == "comment" ? XpTest::comment : XpTest::instruction;
                _next();
                if (!_expect(Tok::lparen, "'('", failed)) {
                    return false;
                }
                if (s.test == XpTest::instruction && _is(Tok::literal)) {
                    _name(s.local_at, s.local_size, _tok.text);
                    s.has_target = true;
                    _next();
                }
                if (!_expect(Tok::rparen, "')'", failed)) {
                    return false;
                }
            } else if (_is(Tok::name_test)) {
                const std::string_view t = _tok.text;
                const size_t at = _here();
                if (t == "*") {
                    s.test = XpTest::any_name;
                } else {
                    const size_t colon = t.find(':');
                    const std::string prefix(colon == std::string_view::npos ? std::string_view() : t.substr(0, colon));
                    const std::string_view local = colon == std::string_view::npos ? t : t.substr(colon + 1);
                    if (!prefix.empty()) {
                        optional<string> uri = _uri(prefix);
                        if (!uri) {
                            return _fail(failed, at, "the prefix '" + prefix + "' is bound to no namespace");
                        }
                        const std::string_view u = uri->as_string_view();
                        if (_d.names_view().substr(_uri_at, _uri_size) != u) {
                            _name(_uri_at, _uri_size, u);
                        }
                        s.uri_at = _uri_at;
                        s.uri_size = _uri_size;
                    }
                    if (local == "*") {
                        s.test = XpTest::namespace_any;
                    } else {
                        s.test = XpTest::name;
                        _name(s.local_at, s.local_size, local);
                    }
                }
                _next();
            } else {
                if (_end) {
                    failed = error(errc::unexpected_end, _e.size(), string("unexpected end of the expression, expected a node test"));
                    return false;
                }
                return _fail(failed, _here(), "expected a node test: a name, '*', node(), text(), comment() or processing-instruction()");
            }
            return true;
        }

        auto XPathParser::_uri(const std::string& prefix) const -> optional<string> {
            if (prefix == "xml") {
                return string(XmlUri);
            }
            if (!_ns) {
                return nullopt;
            }
            auto it = _ns->find(string(prefix));
            if (it == _ns->end()) {
                return nullopt;
            }
            return it->second;
        }

        auto XPathRun::evaluate() -> Value {
            Value r;
            if (_too_many_namespaces) {
                return r;
            }
            if (_d.depth >= DeepFrom) {
                // a few frames of each kind a level of predicates, at
                // once: room for them made once, not doubled (which
                // cost a deep run 8% of its time, 2026-10-12)
                const size_t n = size_t(_d.depth) + 1;
                _kinds.reserve(6 * n);
                _codes.reserve(n);
                _stepses.reserve(n);
                _steps_.reserve(n);
                _filters.reserve(n);
                _exists_.reserve(n);
                _scans.reserve(n);
                _slots.reserve(n + 8);
                _ns.reserve(4 * n);
            }
            _call_code(_d.top, 0, 1, 1);
            _run();
            if (_over) {
                return r;
            }
            const View v = _view(0);
            r.type = v.type;
            switch (v.type) {
                case XpType::nodes:
                    r.nodes.assign(v.nodes.begin(), v.nodes.end());
                    break;
                case XpType::boolean:
                    r.boolean = v.boolean;
                    break;
                case XpType::number:
                    r.number = v.number;
                    break;
                case XpType::string:
                    r.text = std::move(_slots[0].text);   // the run's last value: taken, not copied
                    break;
            }
            _drop(1);
            return r;
        }

        auto XPathRun::string_value(uint32_t i) const -> std::string_view {
            const XpNode& n = _l.nodes[i];
            switch (n.kind) {
                case xpath::kind::root:
                case xpath::kind::element: {
                    // the common case first: a subtree with no text or one
                    // text node, its value a view of that text (no layout);
                    // the scan stops at a second text node
                    uint32_t first = 0;
                    bool more = false;
                    for (uint32_t j = i + 1; j < n.end; ++j) {
                        if (_l.nodes[j].kind == xpath::kind::text) {
                            if (first != 0) {
                                more = true;
                                break;
                            }
                            first = j;
                        }
                    }
                    if (!more) {
                        return first == 0 ? std::string_view() : _text_of(first);
                    }
                    if (_text_at.empty()) {
                        // the texts in document order, once: a subtree's
                        // are the bytes between its first node's place and
                        // the place of the node past it
                        const size_t count = _l.nodes.size();
                        _text_at.resize(count + 1);
                        size_t total = 0;
                        for (size_t j = 0; j < count; ++j) {
                            _text_at[j] = total;
                            if (_l.nodes[j].kind == xpath::kind::text) {
                                total += _text_of(uint32_t(j)).size();
                            }
                        }
                        _text_at[count] = total;
                        _all_text.reserve(total);
                        for (size_t j = 0; j < count; ++j) {
                            if (_l.nodes[j].kind == xpath::kind::text) {
                                _all_text += _text_of(uint32_t(j));
                            }
                        }
                    }
                    return std::string_view(_all_text).substr(_text_at[i], _text_at[n.end] - _text_at[i]);
                }
                case xpath::kind::text:
                case xpath::kind::comment:
                case xpath::kind::instruction:
                    return _text_of(i);
                case xpath::kind::attribute:
                    return _l.tree[n.tree].attributes()[n.attribute].value.as_string_view();
                case xpath::kind::namespace_node:
                    return _l.ns[n.prefix].second;
            }
            return {};
        }

        auto XPathRun::_string_value(uint32_t i) const -> std::string_view {
            const XpNode& n = _l.nodes[i];
            const std::string_view s = string_value(i);
            const bool walk = n.kind == xpath::kind::root || n.kind == xpath::kind::element;
            _spend((walk ? n.end - i : 1) + s.size() / 64);
            return s;
        }

        auto XPathRun::qname(uint32_t i) const -> std::string {
            const XpNode& n = _l.nodes[i];
            switch (n.kind) {
                case xpath::kind::element:
                case xpath::kind::instruction:
                    return std::string(_l.tree[n.tree].name().as_string_view());
                case xpath::kind::attribute:
                    return std::string(_l.tree[n.tree].attributes()[n.attribute].name.as_string_view());
                case xpath::kind::namespace_node:
                    return _l.ns[n.prefix].first;
                default:
                    return {};
            }
        }

        auto XPathRun::local(uint32_t i) const -> std::string {
            std::string q = qname(i);
            const XpNode& n = _l.nodes[i];
            if (n.kind == xpath::kind::element || n.kind == xpath::kind::attribute) {
                const size_t colon = q.find(':');
                if (colon != std::string::npos) {
                    return q.substr(colon + 1);
                }
            }
            return q;
        }

        auto XPathRun::uri(uint32_t i) const -> std::string {
            const XpNode& n = _l.nodes[i];
            if (n.kind == xpath::kind::element) {
                return std::string(_l.tree[n.tree].namespace_uri().as_string_view());
            }
            if (n.kind == xpath::kind::attribute) {
                return std::string(_l.tree[n.tree].attributes()[n.attribute].namespace_uri.as_string_view());
            }
            return {};
        }

        double XPathRun::to_number(const View& v) const {
            switch (v.type) {
                case XpType::nodes:
                    return xp_string_number(to_string(v));
                case XpType::boolean:
                    return v.boolean ? 1 : 0;
                case XpType::number:
                    return v.number;
                case XpType::string:
                    return xp_string_number(v.text);
            }
            return 0;
        }

        bool XPathRun::to_boolean(const View& v) noexcept {
            switch (v.type) {
                case XpType::nodes:
                    return !v.nodes.empty();
                case XpType::boolean:
                    return v.boolean;
                case XpType::number:
                    return v.number != 0 && !std::isnan(v.number);
                case XpType::string:
                    return !v.text.empty();
            }
            return false;
        }

        void XPathRun::_lay_out(const xml& top) {
            _l.nodes.push_back(XpNode{xpath::kind::root});
            if (!top.exists()) {
                _l.nodes[0].end = 1;
                return;
            }
            struct Frame {
                uint32_t index;
                uint32_t next_child;
                uint32_t last_child;   // the last child laid out, to link its sibling
                size_t ns_from;        // the in-scope namespaces of the frame: ns_scope[ns_from ...]
            };
            std::vector<Frame> stack;
            // the namespaces in scope: a stack of bindings, each one's
            // prefix and uri in _l.ns once (a namespace node refers to
            // it), each prefix's newest binding live and the ones it
            // hides not, until it is popped. The live ones are linked in
            // the stack's order, a hidden one taken out of the list and
            // put back where it was when the binding over it is popped
            // (the stack pops in the reverse order of the pushes), so
            // that the in-scope set of an element is a walk over the
            // live bindings alone: not every binding compared with every
            // other (the audit's enc-text 16), nor the hidden ones of a
            // prefix declared again at every level
            static constexpr uint32_t NoBinding = uint32_t(-1);
            size_t namespace_nodes = 0;   // laid out so far
            struct Bound {
                uint32_t ns;        // the prefix and the uri, in _l.ns
                uint32_t hidden;    // the binding of the prefix it hides, NoBinding none
                uint32_t previous;  // the live binding before it, NoBinding none (kept while it is hidden)
                uint32_t next;      // after it
            };
            std::vector<Bound> scope;
            uint32_t head = NoBinding, tail = NoBinding;   // the first and the last live binding
            auto take_out = [&](uint32_t k) noexcept {
                const Bound& b = scope[k];
                (b.previous != NoBinding ? scope[b.previous].next : head) = b.next;
                (b.next != NoBinding ? scope[b.next].previous : tail) = b.previous;
            };
            auto put_back = [&](uint32_t k) noexcept {
                const Bound& b = scope[k];
                (b.previous != NoBinding ? scope[b.previous].next : head) = k;
                (b.next != NoBinding ? scope[b.next].previous : tail) = k;
            };
            std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> newest;   // a prefix's live binding
            auto bind = [&](std::string_view prefix, std::string_view uri) {
                const uint32_t at = uint32_t(scope.size());
                uint32_t hidden = NoBinding;
                auto it = newest.find(prefix);
                if (it == newest.end()) {
                    newest.emplace(std::string(prefix), at);
                } else {
                    hidden = it->second;
                    take_out(hidden);
                    it->second = at;
                }
                scope.push_back(Bound{uint32_t(_l.ns.size()), hidden, tail, NoBinding});
                (tail != NoBinding ? scope[tail].next : head) = at;
                tail = at;
                _l.ns.emplace_back(std::string(prefix), std::string(uri));
            };
            auto unbind = [&](size_t size) noexcept {
                while (scope.size() > size) {
                    // the top binding is live and the last of the list
                    const uint32_t top = uint32_t(scope.size() - 1);
                    take_out(top);
                    const Bound& b = scope[top];
                    auto it = newest.find(_l.ns[b.ns].first);
                    if (b.hidden == NoBinding) {
                        newest.erase(it);
                    } else {
                        it->second = b.hidden;
                        put_back(b.hidden);
                    }
                    scope.pop_back();
                }
            };
            if (_d.namespaces) {
                bind("xml", XmlUri);
            }
            auto place = [&](const xml& x, uint32_t parent) -> uint32_t {
                const uint32_t index = uint32_t(_l.nodes.size());
                XpNode n;
                n.parent = parent;
                n.tree = uint32_t(_l.tree.size());
                _l.tree.push_back(x);
                switch (x.type()) {
                    case xml::kind::element: n.kind = xpath::kind::element; break;
                    case xml::kind::text: n.kind = xpath::kind::text; break;
                    case xml::kind::comment: n.kind = xpath::kind::comment; break;
                    default: n.kind = xpath::kind::instruction; break;
                }
                _l.nodes.push_back(n);
                // link it to its parent's children
                XpNode& p = _l.nodes[parent];
                if (!stack.empty() && stack.back().index == parent && stack.back().last_child) {
                    _l.nodes[stack.back().last_child].next_sibling = index;
                } else if (parent == 0 || !p.first_child) {
                    p.first_child = index;
                }
                if (!stack.empty() && stack.back().index == parent) {
                    stack.back().last_child = index;
                }
                if (n.kind == xpath::kind::element) {
                    const size_t scope_from = scope.size();
                    const auto attrs = x.attributes();
                    if (_d.namespaces) {
                        // the declarations of the element over the scope
                        for (const auto& a : attrs) {
                            if (a.namespace_uri.as_string_view() != XmlnsUri) {
                                continue;
                            }
                            std::string_view name = a.name.as_string_view();
                            bind(name == "xmlns" ? std::string_view() : name.substr(6), a.value.as_string_view());
                        }
                        // the namespace nodes: each prefix in scope once, its
                        // last binding, in the order of those bindings; an
                        // empty default undeclaring
                        for (uint32_t k = head; k != NoBinding && !_too_many_namespaces; k = scope[k].next) {
                            const Bound& b = scope[k];
                            if (_l.ns[b.ns].second.empty()) {
                                continue;
                            }
                            // each element a node of each binding in
                            // scope: a root of 20 000 declarations over
                            // 50 000 elements would be 10^9 nodes. Past
                            // 64 times the other nodes (and a million) the
                            // run gives no result (_too_many_namespaces)
                            if (++namespace_nodes > MaxNamespaceNodesFloor
                                && namespace_nodes > MaxNamespaceNodesPerNode * (_l.nodes.size() - (namespace_nodes - 1))) {
                                _too_many_namespaces = true;
                                break;
                            }
                            XpNode ns;
                            ns.kind = xpath::kind::namespace_node;
                            ns.parent = index;
                            ns.tree = n.tree;
                            ns.prefix = b.ns;
                            ns.end = uint32_t(_l.nodes.size()) + 1;
                            _l.nodes.push_back(ns);
                        }
                    }
                    for (uint32_t k = 0; k < attrs.size(); ++k) {
                        if (attrs[k].namespace_uri.as_string_view() == XmlnsUri) {
                            continue;   // xmlns: a namespace node, no attribute
                        }
                        XpNode a;
                        a.kind = xpath::kind::attribute;
                        a.parent = index;
                        a.tree = n.tree;
                        a.attribute = k;
                        a.end = uint32_t(_l.nodes.size()) + 1;
                        _l.nodes.push_back(a);
                    }
                    stack.push_back(Frame{index, 0, 0, scope_from});
                } else {
                    _l.nodes[index].end = index + 1;
                }
                return index;
            };
            place(top, 0);
            _l.nodes[0].first_child = 1;
            while (!stack.empty()) {
                Frame& f = stack.back();
                const xml& x = _l.tree[_l.nodes[f.index].tree];
                const auto kids = x.children();
                if (f.next_child < kids.size()) {
                    const uint32_t k = f.next_child++;
                    place(kids[k], f.index);
                    continue;
                }
                _l.nodes[f.index].end = uint32_t(_l.nodes.size());
                unbind(f.ns_from);
                stack.pop_back();
            }
            _l.nodes[0].end = uint32_t(_l.nodes.size());
        }

        bool XPathRun::_test(const XpStep& s, uint32_t i) const {
            const XpNode& n = _l.nodes[i];
            const xpath::kind principal = s.axis == XpAxis::attribute ? xpath::kind::attribute
                : s.axis == XpAxis::namespace_ ? xpath::kind::namespace_node : xpath::kind::element;
            switch (s.test) {
                case XpTest::node:
                    return true;
                case XpTest::text:
                    return n.kind == xpath::kind::text;
                case XpTest::comment:
                    return n.kind == xpath::kind::comment;
                case XpTest::instruction:
                    return n.kind == xpath::kind::instruction && (!s.has_target || _l.tree[n.tree].name().as_string_view() == _d.local(s));
                case XpTest::any_name:
                    return n.kind == principal;
                case XpTest::namespace_any:
                    return n.kind == principal && principal != xpath::kind::namespace_node && uri(i) == _d.uri(s);
                case XpTest::name:
                    if (n.kind != principal) {
                        return false;
                    }
                    if (principal == xpath::kind::namespace_node) {
                        return _d.uri(s).empty() && qname(i) == _d.local(s);
                    }
                    return local(i) == _d.local(s) && uri(i) == _d.uri(s);
            }
            return false;
        }

        void XPathRun::_axis(XpAxis a, uint32_t i, std::vector<uint32_t>& out) const {
            const XpNode& n = _l.nodes[i];
            const bool tree_node = n.kind != xpath::kind::attribute && n.kind != xpath::kind::namespace_node;
            auto content = [&](uint32_t j) {
                const auto k = _l.nodes[j].kind;
                return k != xpath::kind::attribute && k != xpath::kind::namespace_node;
            };
            switch (a) {
                case XpAxis::self:
                    out.push_back(i);
                    return;
                case XpAxis::child:
                    if (tree_node) {
                        for (uint32_t c = n.first_child; c; c = _l.nodes[c].next_sibling) {
                            out.push_back(c);
                        }
                    }
                    return;
                case XpAxis::descendant_or_self:
                    out.push_back(i);
                    [[fallthrough]];
                case XpAxis::descendant:
                    if (tree_node) {
                        for (uint32_t j = i + 1; j < n.end; ++j) {
                            if (content(j)) {
                                out.push_back(j);
                            }
                        }
                    }
                    return;
                case XpAxis::parent:
                    if (i != 0) {
                        out.push_back(n.parent);
                    }
                    return;
                case XpAxis::ancestor_or_self:
                    out.push_back(i);
                    [[fallthrough]];
                case XpAxis::ancestor:
                    for (uint32_t j = i; j != 0;) {
                        j = _l.nodes[j].parent;
                        out.push_back(j);
                    }
                    return;
                case XpAxis::attribute:
                    if (n.kind == xpath::kind::element) {
                        for (uint32_t j = i + 1; j < n.end && _l.nodes[j].parent == i && !content(j); ++j) {
                            if (_l.nodes[j].kind == xpath::kind::attribute) {
                                out.push_back(j);
                            }
                        }
                    }
                    return;
                case XpAxis::namespace_:
                    if (n.kind == xpath::kind::element) {
                        for (uint32_t j = i + 1; j < n.end && _l.nodes[j].parent == i && !content(j); ++j) {
                            if (_l.nodes[j].kind == xpath::kind::namespace_node) {
                                out.push_back(j);
                            }
                        }
                    }
                    return;
                case XpAxis::following_sibling:
                    if (tree_node && i != 0) {
                        for (uint32_t c = n.next_sibling; c; c = _l.nodes[c].next_sibling) {
                            out.push_back(c);
                        }
                    }
                    return;
                case XpAxis::preceding_sibling:
                    if (tree_node && i != 0) {
                        std::vector<uint32_t> before;
                        for (uint32_t c = _l.nodes[n.parent].first_child; c && c != i; c = _l.nodes[c].next_sibling) {
                            before.push_back(c);
                        }
                        out.insert(out.end(), before.rbegin(), before.rend());
                    }
                    return;
                case XpAxis::following: {
                    const uint32_t from = _following_from(i);
                    for (uint32_t j = from; j < _l.nodes.size(); ++j) {
                        if (content(j)) {
                            out.push_back(j);
                        }
                    }
                    return;
                }
                case XpAxis::preceding: {
                    // before the node, but its ancestors
                    const uint32_t self = tree_node ? i : n.parent;
                    std::vector<bool> ancestor(self + 1, false);
                    for (uint32_t j = self; j != 0;) {
                        j = _l.nodes[j].parent;
                        ancestor[j] = true;
                    }
                    if (!tree_node) {
                        ancestor[self] = true;
                    }
                    for (uint32_t j = self; j-- > 1;) {
                        if (content(j) && !ancestor[j]) {
                            out.push_back(j);
                        }
                    }
                    return;
                }
            }
        }

        uint32_t XPathRun::_following_from(uint32_t i) const noexcept {
            const XpNode& n = _l.nodes[i];
            if (_content(i)) {
                return n.end;
            }
            const XpNode& e = _l.nodes[n.parent];
            return e.first_child ? e.first_child : e.end;
        }

        auto XPathRun::_match(const XpStep& s) -> Matches& {
            if (_match_of.empty()) {
                _match_of.assign(_d.steps.size(), UINT32_MAX);
            }
            uint32_t& entry = _match_of[size_t(&s - _d.steps.data())];
            if (entry == UINT32_MAX) {
                for (size_t k = 0; k < _match_steps.size(); ++k) {
                    if (_same_index(*_match_steps[k], s)) {
                        entry = uint32_t(k);
                        return _matches[k];
                    }
                }
                entry = uint32_t(_matches.size());
                _matches.emplace_back();
                _match_steps.push_back(&s);
            }
            return _matches[entry];
        }

        bool XPathRun::_same_index(const XpStep& a, const XpStep& b) const noexcept {
            if (&a == &b) {
                return true;
            }
            // an index holds the nodes of the test that pass the predicates
            // which keep a node by itself: shared only where there are none
            const std::string_view names = _d.names_view();
            return a.node_predicates == 0 && b.node_predicates == 0 && a.axis == b.axis && a.test == b.test && a.has_target == b.has_target
                && names.substr(a.uri_at, a.uri_size) == names.substr(b.uri_at, b.uri_size)
                && names.substr(a.local_at, a.local_size) == names.substr(b.local_at, b.local_size);
        }

        size_t& XPathRun::_walked(const XpStep& s) {
            if (_walked_.empty()) {
                _walked_.resize(_d.steps.size());
            }
            return _walked_[size_t(&s - _d.steps.data())];
        }

        void XPathRun::_call_code(uint32_t fragment, uint32_t node, uint32_t position, uint32_t size) {
            _spend(1);   // a predicate's evaluation for a node (and the expression's own)
            const XpFragment& x = _d.fragments[fragment];
            _kinds.push_back(FrameKind::code);
            _codes.push_back(CodeFrame{x.begin, x.begin, x.end, node, position, size});
        }

        void XPathRun::_call_filter(uint32_t fragment, size_t b) {
            _kinds.push_back(FrameKind::filter);
            FilterFrame& f = _filters.emplace_back();
            f.fragment = fragment;
            f.b = b;
        }

        void XPathRun::_call_step(const XpStep& s, size_t b) {
            _kinds.push_back(FrameKind::step);
            StepFrame& f = _steps_.emplace_back();
            f.step = uint32_t(&s - _d.steps.data());
            f.from_b = b;
        }

        void XPathRun::_call_first(const XpStep& s, uint32_t i, uint32_t limit, bool indexed) {
            _kinds.push_back(FrameKind::scan);
            ScanFrame& f = _scans.emplace_back();
            f.step = uint32_t(&s - _d.steps.data());
            f.node = i;
            f.limit = limit;
            f.indexed = indexed;
            f.out_b = f.outs = _ns.size();
        }

        void XPathRun::_pop_frame() noexcept {
            switch (_kinds.back()) {
                case FrameKind::code: _codes.pop_back(); break;
                case FrameKind::steps: _stepses.pop_back(); break;
                case FrameKind::step: _steps_.pop_back(); break;
                case FrameKind::filter: _filters.pop_back(); break;
                case FrameKind::exists: _exists_.pop_back(); break;
                case FrameKind::scan: _scans.pop_back(); break;
            }
            _kinds.pop_back();
        }

        void XPathRun::_run() {
            while (!_kinds.empty() && !_over) {
                switch (_kinds.back()) {
                    case FrameKind::code:
                        _code();
                        break;
                    case FrameKind::steps:
                        _steps();
                        break;
                    case FrameKind::step:
                        _step();
                        break;
                    case FrameKind::filter:
                        _filter();
                        break;
                    case FrameKind::exists:
                        _exists();
                        break;
                    case FrameKind::scan:
                        _scan();
                        break;
                }
            }
        }

        auto XPathRun::_push(XpType t) -> Slot& {
            if (_sp == _slots.size()) {
                _slots.emplace_back();
            }
            Slot& s = _slots[_sp++];
            s.type = t;
            s.begin = _ns.size();
            return s;
        }

        void XPathRun::_drop(size_t n) noexcept {
            if (n) {
                _sp -= n;
                _ns.resize(_slots[_sp].begin);
            }
        }

        auto XPathRun::_view(size_t i) const noexcept -> View {
            const Slot& s = _slots[i];
            View v{s.type, {}, s.boolean, s.number, s.text};
            if (s.type == XpType::nodes) {
                const size_t end = i + 1 < _sp ? _slots[i + 1].begin : _ns.size();
                v.nodes = std::span<const uint32_t>(_ns.data() + s.begin, end - s.begin);
            }
            return v;
        }

        void XPathRun::_code() {
            CodeFrame& f = _codes.back();
            const XpCode* code = _d.code.data();
            while (f.pc < f.end) {
                const XpCode& x = code[f.pc++];
                switch (x.op) {
                    case XpOp::number:
                        _push_number(_d.numbers[x.arg]);
                        break;
                    case XpOp::literal:
                        _push(XpType::string).text = std::string(_d.literals[x.arg].as_string_view());
                        break;
                    case XpOp::or_jump: {
                        const bool b = to_boolean(_view(_sp - 1));
                        _drop(1);
                        if (b) {
                            _push_bool(true);
                            f.pc = f.begin + x.arg;
                        }
                        break;
                    }
                    case XpOp::and_jump: {
                        const bool b = to_boolean(_view(_sp - 1));
                        _drop(1);
                        if (!b) {
                            _push_bool(false);
                            f.pc = f.begin + x.arg;
                        }
                        break;
                    }
                    case XpOp::boolean: {
                        const bool b = to_boolean(_view(_sp - 1));
                        _drop(1);
                        _push_bool(b);
                        break;
                    }
                    case XpOp::eq:
                    case XpOp::ne:
                    case XpOp::lt:
                    case XpOp::le:
                    case XpOp::gt:
                    case XpOp::ge: {
                        const bool r = _compare(x.op, _view(_sp - 2), _view(_sp - 1));
                        _drop(2);
                        _push_bool(r);
                        break;
                    }
                    case XpOp::add:
                    case XpOp::sub:
                    case XpOp::mul:
                    case XpOp::div:
                    case XpOp::mod: {
                        const double a = to_number(_view(_sp - 2));
                        const double b = to_number(_view(_sp - 1));
                        _drop(2);
                        _push_number(x.op == XpOp::add ? a + b
                                     : x.op == XpOp::sub ? a - b
                                     : x.op == XpOp::mul ? a * b
                                     : x.op == XpOp::div ? a / b
                                     : std::fmod(a, b));
                        break;
                    }
                    case XpOp::neg: {
                        const double a = to_number(_view(_sp - 1));
                        _drop(1);
                        _push_number(-a);
                        break;
                    }
                    case XpOp::union_: {
                        // the two node-sets lie one after the other
                        --_sp;
                        _sort_unique(_slots[_sp - 1].begin);
                        break;
                    }
                    case XpOp::function:
                        _function(x, f);
                        break;
                    case XpOp::start:
                        _push(XpType::nodes);
                        _ns.push_back(x.arg ? 0u : f.node);
                        break;
                    case XpOp::steps: {
                        const XpPath& p = _d.paths[x.arg];
                        const size_t b = _slots[_sp - 1].begin;
                        if (!p.predicates) {
                            _plain_steps(p, b);
                            break;
                        }
                        _kinds.push_back(FrameKind::steps);
                        _stepses.push_back(StepsFrame{b, p.first, false});
                        return;
                    }
                    case XpOp::jump:
                        f.pc = f.begin + x.arg;
                        break;
                    case XpOp::predicate:
                        // in document order: a filter's axis is the child axis
                        _call_filter(x.arg, _slots[_sp - 1].begin);
                        return;
                }
            }
            _pop_frame();
        }

        void XPathRun::_steps() {
            StepsFrame& f = _stepses.back();
            for (;;) {
                if (f.next == UINT32_MAX || (f.started && _ns.size() == f.b)) {
                    _pop_frame();
                    return;
                }
                const XpStep& s = _d.steps[f.next];
                f.next = s.next;
                f.started = true;
                if (!s.predicates_count) {
                    _plain_step(s, f.b);
                    continue;
                }
                _call_step(s, f.b);
                return;
            }
        }

        void XPathRun::_plain_steps(const XpPath& p, size_t b) {
            for (uint32_t i = p.first; i != UINT32_MAX; i = _d.steps[i].next) {
                _plain_step(_d.steps[i], b);
                if (_ns.size() == b) {
                    break;
                }
            }
        }

        void XPathRun::_plain_step(const XpStep& s, size_t b) {
            const std::span<const uint32_t> from(_ns.data() + b, _ns.size() - b);
            _scratch.clear();
            if (!_plain && _union(s, from, _scratch)) {
                _ns.resize(b);
                _ns.insert(_ns.end(), _scratch.begin(), _scratch.end());
                return;
            }
            for (uint32_t i : from) {
                _axis_buffer.clear();
                _axis(s.axis, i, _axis_buffer);
                if (!_spend(_axis_buffer.size())) {
                    break;
                }
                for (uint32_t j : _axis_buffer) {
                    if (_test(s, j)) {
                        _scratch.push_back(j);
                    }
                }
            }
            std::sort(_scratch.begin(), _scratch.end());
            _scratch.erase(std::unique(_scratch.begin(), _scratch.end()), _scratch.end());
            _ns.resize(b);
            _ns.insert(_ns.end(), _scratch.begin(), _scratch.end());
        }

        bool XPathRun::_union(const XpStep& s, std::span<const uint32_t> from, std::vector<uint32_t>& out) {
            const uint32_t size = uint32_t(_l.nodes.size());
            switch (s.axis) {
                case XpAxis::following: {
                    uint32_t start = size;
                    for (uint32_t i : from) {
                        start = std::min(start, _following_from(i));
                    }
                    _spend(size - start);
                    for (uint32_t j = start; j < size; ++j) {
                        if (_content(j) && _test(s, j)) {
                            out.push_back(j);
                        }
                    }
                    return true;
                }
                case XpAxis::preceding: {
                    uint32_t self = 0;
                    for (uint32_t i : from) {
                        self = std::max(self, _preceding_before(i));
                    }
                    _spend(self);
                    for (uint32_t j = 1; j < self; ++j) {
                        if (_content(j) && _l.nodes[j].end <= self && _test(s, j)) {
                            out.push_back(j);
                        }
                    }
                    return true;
                }
                case XpAxis::descendant:
                case XpAxis::descendant_or_self: {
                    std::vector<uint32_t> ordered(from.begin(), from.end());
                    if (!std::is_sorted(ordered.begin(), ordered.end())) {
                        std::sort(ordered.begin(), ordered.end());
                    }
                    const bool self = s.axis == XpAxis::descendant_or_self;
                    uint32_t covered = 0;   // the end of the last subtree taken
                    for (uint32_t i : ordered) {
                        if (self && _test(s, i)) {
                            out.push_back(i);
                        }
                        if (!_content(i) || i < covered) {
                            continue;   // no subtree, or one inside the last
                        }
                        const uint32_t end = _l.nodes[i].end;
                        _spend(end - i);
                        for (uint32_t j = i + 1; j < end; ++j) {
                            if (_content(j) && _test(s, j)) {
                                out.push_back(j);
                            }
                        }
                        covered = end;
                    }
                    break;
                }
                case XpAxis::following_sibling:
                case XpAxis::preceding_sibling: {
                    // a parent's earliest (latest) child among the nodes
                    const bool after = s.axis == XpAxis::following_sibling;
                    std::unordered_map<uint32_t, uint32_t, sgcl::detail::KeyedHash> chosen;
                    for (uint32_t i : from) {
                        if (i == 0 || !_content(i)) {
                            continue;
                        }
                        auto [it, fresh] = chosen.try_emplace(_l.nodes[i].parent, i);
                        if (!fresh) {
                            it->second = after ? std::min(it->second, i) : std::max(it->second, i);
                        }
                    }
                    size_t walked = 0;
                    for (const auto& [parent, child] : chosen) {
                        if (after) {
                            for (uint32_t c = _l.nodes[child].next_sibling; c; c = _l.nodes[c].next_sibling) {
                                ++walked;
                                if (_test(s, c)) {
                                    out.push_back(c);
                                }
                            }
                        } else {
                            for (uint32_t c = _l.nodes[parent].first_child; c && c != child; c = _l.nodes[c].next_sibling) {
                                ++walked;
                                if (_test(s, c)) {
                                    out.push_back(c);
                                }
                            }
                        }
                    }
                    _spend(walked);
                    break;
                }
                default:
                    return false;
            }
            if (from.size() > 1) {   // one node's axis is in order already
                std::sort(out.begin(), out.end());
                out.erase(std::unique(out.begin(), out.end()), out.end());
            }
            return true;
        }

        void XPathRun::_step() {
            StepFrame& f = _steps_.back();
            const XpStep& s = _d.steps[f.step];
            const std::span<const uint32_t> predicates = _d.predicates_of(s);
            enum : uint8_t { Start, Union, Next, Kept };
            for (;;) {
                switch (f.state) {
                    case Start: {
                        f.from_e = _ns.size();
                        f.k = 0;
                        const std::span<const uint32_t> from(_ns.data() + f.from_b, f.from_e - f.from_b);
                        // predicates that keep a node by the node alone
                        // ([@x], [name() = 'a']) are the same over the
                        // union as over each node's axis: //p/following::*[@x]
                        // is one walk and each node's predicate once, not
                        // each p's axis filtered again
                        _scratch.clear();
                        if (!_plain && s.position_free && _union(s, from, _scratch)) {
                            _ns.insert(_ns.end(), _scratch.begin(), _scratch.end());
                            f.state = Union;
                            continue;
                        }
                        if (!_plain && s.position_free && !predicates.empty() && from.size() > 1) {
                            // the other axes (parent, ancestor, child, ...):
                            // each node's axis gathered, each node filtered
                            // once, not once for each node whose axis holds
                            // it (/r/p/parent::*[...] over many p)
                            for (uint32_t i : from) {
                                _axis_buffer.clear();
                                _axis(s.axis, i, _axis_buffer);
                                if (!_spend(_axis_buffer.size())) {
                                    return;
                                }
                                for (uint32_t j : _axis_buffer) {
                                    if (_test(s, j)) {
                                        _scratch.push_back(j);
                                    }
                                }
                            }
                            std::sort(_scratch.begin(), _scratch.end());
                            _scratch.erase(std::unique(_scratch.begin(), _scratch.end()), _scratch.end());
                            _ns.insert(_ns.end(), _scratch.begin(), _scratch.end());
                            f.state = Union;
                            continue;
                        }
                        // the first predicate that is no predicate of the
                        // node alone, a number: the position as far as
                        // each axis is taken (the ones before it are
                        // passed by _passes: [@y][2])
                        f.limit = NoLimit;
                        f.at = s.node_predicates;
                        if (!_plain && f.at < predicates.size()) {
                            const XpFragment& first = _d.fragments[predicates[f.at]];
                            if (first.is_number) {
                                // a position no node has selects none: [0], [1.5], [NaN]
                                const double k = _d.numbers[first.number];
                                f.limit = k >= 1 && k == std::floor(k) ? uint32_t(std::min(k, double(_l.nodes.size()))) : 0;
                            }
                        }
                        f.many = from.size() > IndexedFrom;
                        f.i = 0;
                        f.state = Next;
                        continue;
                    }
                    case Union:
                        // the predicates over the union, built over the input
                        if (f.k < predicates.size()) {
                            const uint32_t p = predicates[f.k++];
                            _call_filter(p, f.from_e);
                            return;
                        }
                        _settle(f.from_b, f.from_e);
                        _pop_frame();
                        return;
                    case Next: {
                        if (f.from_b + f.i == f.from_e) {
                            _sort_unique(f.from_e);
                            _settle(f.from_b, f.from_e);
                            _pop_frame();
                            return;
                        }
                        const uint32_t i = _ns[f.from_b + f.i];
                        f.kept_b = _ns.size();
                        f.state = Kept;
                        if (f.limit != NoLimit) {
                            // the predicates before the number were passed already
                            f.k = f.at;
                            if (f.limit) {
                                const bool indexed = f.many || _walked(s) >= _l.nodes.size();
                                _call_first(s, i, f.limit, indexed);
                                return;
                            }
                            continue;
                        }
                        f.k = 0;
                        _axis_buffer.clear();
                        _axis(s.axis, i, _axis_buffer);
                        if (!_spend(_axis_buffer.size())) {
                            return;
                        }
                        for (uint32_t j : _axis_buffer) {
                            if (_test(s, j)) {
                                _ns.push_back(j);
                            }
                        }
                        continue;
                    }
                    case Kept:
                        // the node's nodes, the last of the step's so far
                        if (f.k < predicates.size()) {
                            const uint32_t p = predicates[f.k++];
                            _call_filter(p, f.kept_b);
                            return;
                        }
                        ++f.i;
                        f.state = Next;
                        continue;
                }
            }
        }

        void XPathRun::_filter() {
            FilterFrame& f = _filters.back();
            enum : uint8_t { Start, Next, Exists, Code };
            for (;;) {
                switch (f.state) {
                    case Start: {
                        f.e = _ns.size();
                        f.k = 0;
                        f.w = 0;
                        const XpFragment& x = _d.fragments[f.fragment];
                        f.path = !_plain && x.path >= 0 ? x.path : -1;
                        f.state = Next;
                        continue;
                    }
                    case Next: {
                        if (f.b + f.k == f.e) {
                            _ns.resize(f.b + f.w);
                            _pop_frame();
                            return;
                        }
                        const uint32_t node = _ns[f.b + f.k];
                        if (f.path >= 0) {
                            f.state = Exists;
                            const uint32_t path = uint32_t(f.path);
                            _kinds.push_back(FrameKind::exists);
                            ExistsFrame& e = _exists_.emplace_back();
                            e.path = path;
                            e.node = node;
                            return;
                        }
                        f.state = Code;
                        _call_code(f.fragment, node, f.k + 1, uint32_t(f.e - f.b));
                        return;
                    }
                    case Exists:
                        if (_found) {
                            _ns[f.b + f.w++] = _ns[f.b + f.k];
                        }
                        ++f.k;
                        f.state = Next;
                        continue;
                    case Code: {
                        const View v = _view(_sp - 1);
                        const bool keep = v.type == XpType::number ? v.number == double(f.k + 1) : to_boolean(v);
                        _drop(1);
                        if (keep) {
                            _ns[f.b + f.w++] = _ns[f.b + f.k];
                        }
                        ++f.k;
                        f.state = Next;
                        continue;
                    }
                }
            }
        }

        void XPathRun::_exists() {
            ExistsFrame& f = _exists_.back();
            const XpPath& path = _d.paths[f.path];
            enum : uint8_t { Start, Steps, Next, First };
            for (;;) {
                switch (f.state) {
                    case Start:
                        f.b = _ns.size();
                        _ns.push_back(path.absolute ? 0u : f.node);
                        f.k = path.first;
                        f.state = Steps;
                        continue;
                    case Steps:
                        while (f.k != path.last && _ns.size() > f.b) {
                            const XpStep& s = _d.steps[f.k];
                            f.k = s.next;
                            if (!s.predicates_count) {
                                _plain_step(s, f.b);
                                continue;
                            }
                            _call_step(s, f.b);
                            return;
                        }
                        f.e = _ns.size();
                        f.many = f.e - f.b > IndexedFrom;
                        f.i = 0;
                        f.state = Next;
                        continue;
                    case Next: {
                        if (f.b + f.i == f.e) {
                            _found = false;
                            _ns.resize(f.b);
                            _pop_frame();
                            return;
                        }
                        f.state = First;
                        const XpStep& last = _d.steps[path.last];
                        const bool indexed = f.many || _walked(last) >= _l.nodes.size();
                        _call_first(last, _ns[f.b + f.i], 1, indexed);
                        return;
                    }
                    case First:
                        if (_ns.size() > f.e) {
                            _found = true;
                            _ns.resize(f.b);
                            _pop_frame();
                            return;
                        }
                        ++f.i;
                        f.state = Next;
                        continue;
                }
            }
        }

        void XPathRun::_scan() {
            ScanFrame& f = _scans.back();
            const XpStep& s = _d.steps[f.step];
            enum : uint8_t { Start, Indexed, Walking, Predicate };
            for (;;) {
                switch (f.state) {
                    case Start:
                        if (!_scan_start(f)) {
                            return;   // its index is being made, or there is nothing to walk
                        }
                        continue;
                    case Indexed:
                        _first_indexed(f);
                        _pop_frame();
                        return;
                    case Walking: {
                        uint32_t c = 0;
                        if (!_next(f, c)) {
                            _scan_end(f);
                            _pop_frame();
                            return;
                        }
                        if (!_spend(1)) {
                            return;
                        }
                        if (!_test(s, c)) {
                            continue;
                        }
                        if (s.node_predicates == 0) {
                            _ns.push_back(c);
                            continue;
                        }
                        f.candidate = c;
                        f.k = 0;
                        f.state = Predicate;
                        _call_code(_d.predicates_of(s)[0], c, 1, 1);
                        return;
                    }
                    case Predicate: {
                        const bool pass = to_boolean(_view(_sp - 1));
                        _drop(1);
                        if (pass && ++f.k < s.node_predicates) {
                            _call_code(_d.predicates_of(s)[f.k], f.candidate, 1, 1);
                            return;
                        }
                        if (pass) {
                            _ns.push_back(f.candidate);
                        }
                        f.state = Walking;
                        continue;
                    }
                }
            }
        }

        bool XPathRun::_scan_start(ScanFrame& f) {
            enum : uint8_t { Indexed = 1, Walking = 2 };
            f.state = Walking;
            if (f.walk == Walk::index) {
                f.j = 1;   // an index's walk: no node it is from
                return true;
            }
            const XpStep& s = _d.steps[f.step];
            const uint32_t i = f.node;
            const bool tree_node = _content(i);
            switch (s.axis) {
                case XpAxis::following:
                    if (f.indexed) {
                        return _index(f, false);
                    }
                    f.walk = Walk::following;
                    f.bound = f.j = _following_from(i);
                    return true;
                case XpAxis::preceding:
                    if (f.indexed) {
                        return _index(f, false);
                    }
                    // nearest first, the ancestors left out: a node
                    // before it whose subtree holds it
                    f.walk = Walk::preceding;
                    f.bound = f.j = _preceding_before(i);
                    return true;
                case XpAxis::descendant_or_self:
                case XpAxis::descendant:
                    // the subtree itself, as far as the position
                    f.walk = s.axis == XpAxis::descendant ? Walk::descendant : Walk::descendant_or_self;
                    f.self = s.axis == XpAxis::descendant_or_self;
                    f.j = i + 1;
                    f.bound = tree_node ? _l.nodes[i].end : 0;
                    return true;
                case XpAxis::following_sibling:
                    if (!tree_node || i == 0) {
                        _pop_frame();
                        return false;
                    }
                    if (f.indexed) {
                        return _index(f, true);
                    }
                    f.walk = Walk::following_sibling;
                    f.j = _l.nodes[i].next_sibling;
                    return true;
                case XpAxis::preceding_sibling:
                    if (!tree_node || i == 0) {
                        _pop_frame();
                        return false;
                    }
                    if (f.indexed) {
                        return _index(f, true);
                    }
                    // the siblings before it that pass, then the last
                    // `limit` of them nearest first (_scan_end)
                    f.walk = Walk::preceding_sibling;
                    f.j = _l.nodes[_l.nodes[i].parent].first_child;
                    return true;
                case XpAxis::child:
                    // the children as far as the position, the walk
                    // counted; from many nodes or past the walks'
                    // budget, the first child of the test through the
                    // sibling index (//p[../q] over many p was the
                    // parent's every child for each p)
                    if (!tree_node) {
                        _pop_frame();
                        return false;
                    }
                    if (f.indexed) {
                        return _index(f, true);
                    }
                    f.walk = Walk::child;
                    f.j = _l.nodes[i].first_child;
                    return true;
                default:
                    break;
            }
            // the axes of a node's own few: its attributes, namespaces,
            // ancestors, parent, itself; the axis on _ns, the nodes kept
            // after it
            f.walk = Walk::list;
            _axis(s.axis, i, _ns);
            f.outs = _ns.size();
            _spend(f.outs - f.out_b);
            f.j = 0;
            return true;
        }

        bool XPathRun::_index(ScanFrame& f, bool siblings) {
            f.state = 1;   // Indexed
            Matches& m = _match(_d.steps[f.step]);
            bool& made = siblings ? m.siblings_made : m.all_made;
            if (made) {
                return true;
            }
            made = true;
            const uint32_t step = f.step;
            _kinds.push_back(FrameKind::scan);
            ScanFrame& x = _scans.emplace_back();   // f is not read again
            x.step = step;
            x.walk = Walk::index;
            x.siblings = siblings;
            x.limit = NoLimit;
            x.out_b = x.outs = _ns.size();
            return false;
        }

        bool XPathRun::_next(ScanFrame& f, uint32_t& c) noexcept {
            const uint32_t size = uint32_t(_l.nodes.size());
            const size_t kept = _ns.size() - f.outs;
            switch (f.walk) {
                case Walk::following:
                    while (f.j < size && kept < f.limit) {
                        const uint32_t j = f.j++;
                        if (_content(j)) {
                            c = j;
                            return true;
                        }
                    }
                    return false;
                case Walk::preceding:
                    while (f.j > 1 && kept < f.limit) {
                        const uint32_t j = --f.j;
                        if (_content(j) && _l.nodes[j].end <= f.bound) {
                            c = j;
                            return true;
                        }
                    }
                    return false;
                case Walk::descendant_or_self:
                    if (f.self) {
                        f.self = false;
                        c = f.node;
                        return true;
                    }
                    [[fallthrough]];
                case Walk::descendant:
                    while (f.j < f.bound && kept < f.limit) {
                        const uint32_t j = f.j++;
                        if (_content(j)) {
                            c = j;
                            return true;
                        }
                    }
                    return false;
                case Walk::following_sibling:
                case Walk::child:
                    if (f.j && kept < f.limit) {
                        ++_walked(_d.steps[f.step]);
                        c = f.j;
                        f.j = _l.nodes[c].next_sibling;
                        return true;
                    }
                    return false;
                case Walk::preceding_sibling:
                    if (f.j && f.j != f.node) {
                        ++_walked(_d.steps[f.step]);
                        c = f.j;
                        f.j = _l.nodes[c].next_sibling;
                        return true;
                    }
                    return false;
                case Walk::list:
                    if (f.out_b + f.j < f.outs && kept != f.limit) {
                        c = _ns[f.out_b + f.j++];
                        return true;
                    }
                    return false;
                case Walk::index:
                    while (f.j < size) {
                        const uint32_t j = f.j++;
                        if (_content(j)) {
                            c = j;
                            return true;
                        }
                    }
                    return false;
            }
            return false;
        }

        void XPathRun::_scan_end(ScanFrame& f) {
            switch (f.walk) {
                case Walk::following:
                    _walked(_d.steps[f.step]) += f.j - f.bound;
                    return;
                case Walk::preceding:
                    _walked(_d.steps[f.step]) += f.bound - f.j;
                    return;
                case Walk::preceding_sibling: {
                    // the last `limit` of them, nearest first
                    const size_t n = std::min<size_t>(_ns.size() - f.out_b, f.limit);
                    std::reverse(_ns.end() - ptrdiff_t(n), _ns.end());
                    _settle(f.out_b, _ns.size() - n);
                    return;
                }
                case Walk::list:
                    _settle(f.out_b, f.outs);
                    return;
                case Walk::index: {
                    Matches& m = _match(_d.steps[f.step]);
                    const std::span<const uint32_t> passing(_ns.data() + f.out_b, _ns.size() - f.out_b);
                    if (f.siblings) {
                        _siblings(m, passing);
                    } else {
                        m.all.assign(passing.begin(), passing.end());
                    }
                    _ns.resize(f.out_b);
                    return;
                }
                default:
                    return;
            }
        }

        void XPathRun::_siblings(Matches& m, std::span<const uint32_t> passing) {
            const uint32_t size = uint32_t(_l.nodes.size());
            m.next.assign(size, 0);
            m.previous.assign(size, 0);
            m.before.assign(size, 0);
            std::vector<bool> pass(size, false);
            for (uint32_t j : passing) {
                pass[j] = true;
            }
            std::vector<uint32_t> last(size, 0);   // the last child of a node seen so far
            for (uint32_t j = 1; j < size; ++j) {
                if (!_content(j)) {
                    continue;
                }
                const uint32_t p = _l.nodes[j].parent;
                m.before[j] = last[p];
                last[p] = j;
                m.previous[j] = pass[j] ? j : m.before[j] ? m.previous[m.before[j]] : 0;
            }
            for (uint32_t j = size; j-- > 1;) {
                if (!_content(j)) {
                    continue;
                }
                const uint32_t after = _l.nodes[j].next_sibling;
                m.next[j] = pass[j] ? j : after ? m.next[after] : 0;
            }
        }

        void XPathRun::_first_indexed_walk(ScanFrame& f) {
            const XpStep& s = _d.steps[f.step];
            const Matches& m = _match(s);
            const uint32_t i = f.node;
            const size_t limit = f.limit;
            auto kept = [&] {
                return _ns.size() - f.out_b;
            };
            switch (s.axis) {
                case XpAxis::following: {
                    const uint32_t from = _following_from(i);
                    for (auto it = std::lower_bound(m.all.begin(), m.all.end(), from); it != m.all.end() && kept() < limit; ++it) {
                        _ns.push_back(*it);
                    }
                    return;
                }
                case XpAxis::preceding: {
                    const uint32_t self = _preceding_before(i);
                    for (auto it = std::lower_bound(m.all.begin(), m.all.end(), self); it != m.all.begin() && kept() < limit;) {
                        const uint32_t j = *--it;
                        if (_l.nodes[j].end <= self) {
                            _ns.push_back(j);
                        }
                    }
                    return;
                }
                case XpAxis::following_sibling:
                    for (uint32_t c = _l.nodes[i].next_sibling; c && kept() < limit;) {
                        const uint32_t j = m.next[c];
                        if (!j) {
                            break;
                        }
                        _ns.push_back(j);
                        c = _l.nodes[j].next_sibling;
                    }
                    return;
                case XpAxis::preceding_sibling:
                    for (uint32_t c = m.before[i]; c && kept() < limit;) {
                        const uint32_t j = m.previous[c];
                        if (!j) {
                            break;
                        }
                        _ns.push_back(j);
                        c = m.before[j];
                    }
                    return;
                case XpAxis::child:
                    for (uint32_t c = _l.nodes[i].first_child; c && kept() < limit;) {
                        const uint32_t j = m.next[c];
                        if (!j) {
                            break;
                        }
                        _ns.push_back(j);
                        c = _l.nodes[j].next_sibling;
                    }
                    return;
                default:
                    return;
            }
        }

        bool XPathRun::_compare(XpOp op, const View& a, const View& b) const {
            const bool equality = op == XpOp::eq || op == XpOp::ne;
            auto atoms = [&](double x, double y) {
                switch (op) {
                    case XpOp::eq: return x == y;
                    case XpOp::ne: return x != y;
                    case XpOp::lt: return x < y;
                    case XpOp::le: return x <= y;
                    case XpOp::gt: return x > y;
                    default: return x >= y;
                }
            };
            auto strings = [&](std::string_view x, std::string_view y) {
                if (equality) {
                    return op == XpOp::eq ? x == y : x != y;
                }
                return atoms(xp_string_number(x), xp_string_number(y));
            };
            if (a.type == XpType::nodes && b.type == XpType::nodes) {
                // some pair of the two sets holds; found without trying
                // every pair (the audit's enc-text-rest 4: //a = //b of
                // 50 000 each was 2.5·10⁹ comparisons)
                if (a.nodes.empty() || b.nodes.empty()) {
                    return false;
                }
                if (_plain) {
                    std::vector<std::string_view> bs;
                    for (uint32_t j : b.nodes) {
                        bs.push_back(_string_value(j));
                        if (_over) {
                            return false;   // past max_nodes: the run's value is none
                        }
                    }
                    for (uint32_t i : a.nodes) {
                        const std::string_view sa = _string_value(i);
                        if (_over) {
                            return false;
                        }
                        for (const auto& sb : bs) {
                            if (strings(sa, sb)) {
                                return true;
                            }
                        }
                    }
                    return false;
                }
                if (equality) {
                    // =: a value of a among b's; !=: a value other than
                    // b's when b holds one value alone, always when two
                    // views of the run's texts, not copies of them
                    std::unordered_set<std::string_view, sgcl::detail::KeyedHash, std::equal_to<>> bs;
                    for (uint32_t j : b.nodes) {
                        bs.insert(_string_value(j));
                        if (_over) {
                            return false;
                        }
                    }
                    if (op == XpOp::ne && bs.size() > 1) {
                        return true;
                    }
                    for (uint32_t i : a.nodes) {
                        const std::string_view sa = _string_value(i);
                        if (_over) {
                            return false;
                        }
                        if (op == XpOp::eq ? bs.contains(sa) : sa != *bs.begin()) {
                            return true;
                        }
                    }
                    return false;
                }
                // < <= > >= of numbers: the least of one side against the
                // greatest of the other (NaN compares false with all)
                auto range = [&](std::span<const uint32_t> nodes, double& low, double& high) {
                    low = std::numeric_limits<double>::infinity();
                    high = -low;
                    bool any = false;
                    for (uint32_t i : nodes) {
                        const double x = xp_string_number(_string_value(i));
                        if (_over) {
                            return false;
                        }
                        if (!std::isnan(x)) {
                            low = std::min(low, x);
                            high = std::max(high, x);
                            any = true;
                        }
                    }
                    return any;
                };
                double a_low, a_high, b_low, b_high;
                if (!range(a.nodes, a_low, a_high) || !range(b.nodes, b_low, b_high)) {
                    return false;
                }
                return op == XpOp::lt || op == XpOp::le ? atoms(a_low, b_high) : atoms(a_high, b_low);
            }
            if (a.type == XpType::nodes || b.type == XpType::nodes) {
                const bool left = a.type == XpType::nodes;
                const View& ns = left ? a : b;
                const View& other = left ? b : a;
                if (other.type == XpType::boolean) {
                    const double x = to_boolean(ns) ? 1 : 0, y = other.boolean ? 1 : 0;
                    return left ? atoms(x, y) : atoms(y, x);
                }
                for (uint32_t i : ns.nodes) {
                    const std::string_view s = _string_value(i);
                    if (_over) {
                        return false;
                    }
                    if (other.type == XpType::number) {
                        const double x = xp_string_number(s);
                        if (left ? atoms(x, other.number) : atoms(other.number, x)) {
                            return true;
                        }
                    } else if (left ? strings(s, other.text) : strings(other.text, s)) {
                        return true;
                    }
                }
                return false;
            }
            if (equality) {
                if (a.type == XpType::boolean || b.type == XpType::boolean) {
                    const bool x = to_boolean(a), y = to_boolean(b);
                    return op == XpOp::eq ? x == y : x != y;
                }
                if (a.type == XpType::number || b.type == XpType::number) {
                    return atoms(to_number(a), to_number(b));
                }
                return op == XpOp::eq ? to_string(a) == to_string(b) : to_string(a) != to_string(b);
            }
            return atoms(to_number(a), to_number(b));
        }

        void XPathRun::_function(const XpCode& x, const CodeFrame& c) {
            const size_t n = x.arg;
            const size_t base = _sp - n;
            auto arg = [&](size_t k) {
                return _view(base + k);
            };
            // a value's text where it lies (a node's string-value, a string
            // on the stack), made in `held` only for a number or a boolean
            auto text_of = [&](const View& v, std::string& held) -> std::string_view {
                if (v.type == XpType::nodes) {
                    return v.nodes.empty() ? std::string_view() : _string_value(v.nodes[0]);
                }
                if (v.type == XpType::string) {
                    return v.text;
                }
                held = to_string(v);
                return held;
            };
            auto number = [&](double d) {
                _drop(n);
                _push_number(d);
            };
            auto boolean = [&](bool b) {
                _drop(n);
                _push_bool(b);
            };
            auto text = [&](std::string s) {
                _drop(n);
                _push(XpType::string).text = std::move(s);
            };
            switch (x.fn) {
                case XpFn::last:
                    return number(double(c.size));
                case XpFn::position:
                    return number(double(c.position));
                case XpFn::count:
                    return number(double(arg(0).nodes.size()));
                case XpFn::id: {
                    const View a = arg(0);
                    std::vector<std::string> ids;
                    auto split = [&](std::string_view s) {
                        size_t i = 0;
                        while (i < s.size()) {
                            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) {
                                ++i;
                            }
                            size_t j = i;
                            while (j < s.size() && !(s[j] == ' ' || s[j] == '\t' || s[j] == '\n' || s[j] == '\r')) {
                                ++j;
                            }
                            if (j > i) {
                                ids.emplace_back(s.substr(i, j - i));
                            }
                            i = j;
                        }
                    };
                    if (a.type == XpType::nodes) {
                        for (uint32_t i : a.nodes) {
                            split(_string_value(i));
                            if (_over) {
                                break;
                            }
                        }
                    } else {
                        split(to_string(a));
                    }
                    std::vector<uint32_t> found;
                    if (_plain) {
                        // every attribute against every id: what the
                        // index is checked against
                        for (uint32_t i = 0; i < _l.nodes.size(); ++i) {
                            if (_l.nodes[i].kind != xpath::kind::attribute) {
                                continue;
                            }
                            const auto& at = _l.tree[_l.nodes[i].tree].attributes()[_l.nodes[i].attribute];
                            if (at.namespace_uri.as_string_view() == XmlUri && xml_local(at.name.as_string_view()) == "id"
                                && std::find(ids.begin(), ids.end(), at.value.as_string_view()) != ids.end()) {
                                found.push_back(_l.nodes[i].parent);
                            }
                        }
                    } else {
                        // the elements of each xml:id, indexed once a run
                        // (every attribute against every id, each call,
                        // was O(attributes × ids): the audit's
                        // enc-text-rest 4)
                        if (!_ids_made) {
                            _ids_made = true;
                            for (uint32_t i = 0; i < _l.nodes.size(); ++i) {
                                if (_l.nodes[i].kind != xpath::kind::attribute) {
                                    continue;
                                }
                                const auto& at = _l.tree[_l.nodes[i].tree].attributes()[_l.nodes[i].attribute];
                                if (at.namespace_uri.as_string_view() == XmlUri && xml_local(at.name.as_string_view()) == "id") {
                                    _ids.emplace(at.value.as_string_view(), _l.nodes[i].parent);
                                }
                            }
                        }
                        for (const auto& id : ids) {
                            auto [first, last] = _ids.equal_range(std::string_view(id));
                            for (; first != last; ++first) {
                                found.push_back(first->second);
                            }
                        }
                    }
                    std::sort(found.begin(), found.end());
                    found.erase(std::unique(found.begin(), found.end()), found.end());
                    _drop(n);
                    _push(XpType::nodes);
                    _ns.insert(_ns.end(), found.begin(), found.end());
                    return;
                }
                case XpFn::local_name:
                case XpFn::namespace_uri:
                case XpFn::name: {
                    uint32_t i = c.node;
                    if (n) {
                        if (arg(0).nodes.empty()) {
                            return text({});
                        }
                        i = arg(0).nodes[0];
                    }
                    return text(x.fn == XpFn::local_name ? local(i) : x.fn == XpFn::name ? qname(i) : uri(i));
                }
                case XpFn::string:
                    return text(n == 0 ? std::string(_string_value(c.node)) : to_string(arg(0)));
                case XpFn::concat: {
                    std::string s;
                    for (size_t k = 0; k < n; ++k) {
                        s += to_string(arg(k));
                    }
                    return text(std::move(s));
                }
                case XpFn::starts_with: {
                    const std::string a = to_string(arg(0)), b = to_string(arg(1));
                    return boolean(std::string_view(a).starts_with(b));
                }
                case XpFn::contains: {
                    const std::string a = to_string(arg(0)), b = to_string(arg(1));
                    return boolean(xp_find(a, b) != std::string::npos);
                }
                case XpFn::substring_before: {
                    const std::string a = to_string(arg(0)), b = to_string(arg(1));
                    const size_t at = xp_find(a, b);
                    return text(at == std::string::npos ? std::string() : a.substr(0, at));
                }
                case XpFn::substring_after: {
                    const std::string a = to_string(arg(0)), b = to_string(arg(1));
                    const size_t at = xp_find(a, b);
                    return text(at == std::string::npos ? std::string() : a.substr(at + b.size()));
                }
                case XpFn::substring: {
                    std::string held;
                    const std::string_view s = text_of(arg(0), held);
                    const double start = xp_round(to_number(arg(1)));
                    const double length = n > 2 ? xp_round(to_number(arg(2))) : std::numeric_limits<double>::infinity();
                    // the code points walked where they lie (a lead byte's
                    // width, as xp_length counts them): the ones selected are
                    // a run of the bytes, copied once
                    size_t from = s.size(), to = s.size();
                    size_t k = 0;
                    for (size_t i = 0; i < s.size(); ++k) {
                        const double p = double(k + 1);
                        if (p >= start && p < start + length) {
                            from = std::min(from, i);
                            to = i + xp_point_size(s, i);
                        } else if (from != s.size()) {
                            break;   // past the run
                        }
                        i += xp_point_size(s, i);
                    }
                    return text(from < to ? std::string(s.substr(from, to - from)) : std::string());
                }
                case XpFn::string_length:
                    return number(double(n == 0 ? xp_length(_string_value(c.node)) : xp_length(to_string(arg(0)))));
                case XpFn::normalize_space: {
                    const std::string s = n == 0 ? std::string(_string_value(c.node)) : to_string(arg(0));
                    std::string out;
                    bool space = false;
                    for (char ch : s) {
                        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                            space = !out.empty();
                            continue;
                        }
                        if (space) {
                            out += ' ';
                            space = false;
                        }
                        out += ch;
                    }
                    return text(std::move(out));
                }
                case XpFn::translate: {
                    std::string held;
                    const std::string_view s = text_of(arg(0), held);
                    const auto from = to_string(arg(1)), to = to_string(arg(2));
                    // the string's code points walked where they lie; the
                    // two maps' (as long as the call's own arguments) split
                    const auto pf = xp_points(from), pt = xp_points(to);
                    std::string out;
                    out.reserve(s.size());
                    for (size_t i = 0; i < s.size();) {
                        const std::string_view p(s.data() + i, xp_point_size(s, i));
                        i += p.size();
                        size_t k = 0;
                        while (k < pf.size() && pf[k] != p) {
                            ++k;
                        }
                        if (k == pf.size()) {
                            out += p;
                        } else if (k < pt.size()) {
                            out += pt[k];
                        }
                    }
                    return text(std::move(out));
                }
                case XpFn::boolean:
                    return boolean(to_boolean(arg(0)));
                case XpFn::not_:
                    return boolean(!to_boolean(arg(0)));
                case XpFn::true_:
                    return boolean(true);
                case XpFn::false_:
                    return boolean(false);
                case XpFn::lang: {
                    std::string want = to_string(arg(0));
                    for (uint32_t i = c.node;; i = _l.nodes[i].parent) {
                        if (_l.nodes[i].kind == xpath::kind::element) {
                            for (const auto& a : _l.tree[_l.nodes[i].tree].attributes()) {
                                if (a.namespace_uri.as_string_view() == XmlUri && a.name.as_string_view() == "xml:lang") {
                                    std::string v(a.value.as_string_view());
                                    auto lower = [](std::string s) {
                                        for (char& ch : s) {
                                            ch = ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch;
                                        }
                                        return s;
                                    };
                                    v = lower(v);
                                    want = lower(want);
                                    return boolean(v == want || (v.size() > want.size() && v.compare(0, want.size(), want) == 0 && v[want.size()] == '-'));
                                }
                            }
                        }
                        if (i == 0) {
                            return boolean(false);
                        }
                    }
                }
                case XpFn::number:
                    return number(n == 0 ? xp_string_number(_string_value(c.node)) : to_number(arg(0)));
                case XpFn::sum: {
                    double s = 0;
                    for (uint32_t i : arg(0).nodes) {
                        s += xp_string_number(_string_value(i));
                        if (_over) {
                            break;
                        }
                    }
                    return number(s);
                }
                case XpFn::floor:
                    return number(std::floor(to_number(arg(0))));
                case XpFn::ceiling:
                    return number(std::ceil(to_number(arg(0))));
                case XpFn::round:
                    return number(xp_round(to_number(arg(0))));
            }
        }
    }

    vector<xml> xpath::select(const xml& tree) const noexcept {
        if (_data->fragments[_data->top].type != detail::XpType::nodes) {
            return vector<xml>();
        }
        detail::XPathRun run(*_data, tree);
        return _select(run, tree);
    }

    vector<xpath::node> xpath::nodes(const xml& tree) const noexcept {
        if (_data->fragments[_data->top].type != detail::XpType::nodes) {
            return vector<node>();
        }
        detail::XPathRun run(*_data, tree);
        return _nodes(run, tree);
    }

    expected<vector<xml>, xpath::error> xpath::select(const xml& tree, const options& o) const noexcept {
        if (_data->fragments[_data->top].type != detail::XpType::nodes) {
            return vector<xml>();
        }
        detail::XPathRun run(*_data, tree, o.max_nodes);
        vector<xml> out = _select(run, tree);
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        return out;
    }

    expected<vector<xpath::node>, xpath::error> xpath::nodes(const xml& tree, const options& o) const noexcept {
        if (_data->fragments[_data->top].type != detail::XpType::nodes) {
            return vector<node>();
        }
        detail::XPathRun run(*_data, tree, o.max_nodes);
        vector<node> out = _nodes(run, tree);
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        return out;
    }

    expected<string, xpath::error> xpath::string_of(const xml& tree, const options& o) const noexcept {
        detail::XPathRun run(*_data, tree, o.max_nodes);
        const auto v = run.evaluate();
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        if (v.type == detail::XpType::nodes) {
            return v.nodes.empty() ? string() : string(run.string_value(v.nodes[0]));
        }
        return v.type == detail::XpType::string ? string(v.text) : string(run.to_string(v));
    }

    expected<double, xpath::error> xpath::number_of(const xml& tree, const options& o) const noexcept {
        detail::XPathRun run(*_data, tree, o.max_nodes);
        const auto v = run.evaluate();
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        return run.to_number(v);
    }

    expected<bool, xpath::error> xpath::boolean_of(const xml& tree, const options& o) const noexcept {
        detail::XPathRun run(*_data, tree, o.max_nodes);
        const auto v = run.evaluate();
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        return detail::XPathRun::to_boolean(v);
    }

    vector<xml> xpath::_select(detail::XPathRun& run, const xml& tree) const noexcept {
        vector<xml> out;
        const auto v = run.evaluate();
        const auto& l = run.layout();
        for (uint32_t i : v.nodes) {
            const auto& n = l.nodes[i];
            if (n.kind == kind::root) {
                if (tree.exists()) {
                    out.push_back(tree);
                }
            } else if (n.kind != kind::attribute && n.kind != kind::namespace_node) {
                out.push_back(l.tree[n.tree]);
            }
        }
        return out;
    }

    vector<xpath::node> xpath::_nodes(detail::XPathRun& run, const xml& tree) const noexcept {
        vector<node> out;
        const auto v = run.evaluate();
        const auto& l = run.layout();
        for (uint32_t i : v.nodes) {
            const auto& n = l.nodes[i];
            node r;
            r.kind = n.kind;
            r.value = n.kind == kind::root ? tree : l.tree[n.tree];
            r.name = string(run.qname(i));
            r.text = string(run.string_value(i));
            out.push_back(std::move(r));
        }
        return out;
    }

    xpath::result_type xpath::type() const noexcept {
        switch (_data->fragments[_data->top].type) {
            case detail::XpType::nodes: return result_type::node_set;
            case detail::XpType::boolean: return result_type::boolean;
            case detail::XpType::number: return result_type::number;
            case detail::XpType::string: return result_type::string;
        }
        return result_type::node_set;
    }

    expected<vector<xml>, xml::error> xml::select(const string& path) const noexcept {
        auto x = xpath::parse(path);
        if (!x) {
            return unexpected<error>(std::move(x.error()));
        }
        return x->select(*this);
    }

    expected<vector<xml>, xml::error> xml::select(const string& path, const map<string, string>& namespaces) const noexcept {
        auto x = xpath::parse(path, namespaces);
        if (!x) {
            return unexpected<error>(std::move(x.error()));
        }
        return x->select(*this);
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        bool XPathParser::parse(error& failed) {
            if (!utf8_text_valid(_e.data(), _e.data() + _e.size())) {
                return _fail(failed, 0, "invalid UTF-8");
            }
            // the tokens checked first, so that an error of the lexer
            // is reported wherever a parse would stop; then read again,
            // one at a time, as the parser asks: no token is kept, the
            // text is (the expression's memory is the frames of its
            // nesting and the code it compiles to)
            // what the compiled expression will hold, counted from the
            // tokens, so that its lists are allocated once at their
            // size: no room doubled for nothing kept for its life
            size_t predicates = 0, steps = 0, paths = 0, code = 0, numbers = 0, literals = 0, names = 0;
            size_t depth = 0, deepest = 0;   // of ( and [: the marks the parse holds at once
            size_t brackets = 0, predicates_deepest = 0;   // of [ alone: the parse's frames a level, and a run's
            size_t functions = 0;            // the calls: a frame of their own, and their PathExpr's, while the arguments are read
            for (;;) {
                const bool operand_position = !_operator_position();
                const bool continues = _has_prev && (_prev == Tok::slash || _prev == Tok::slashslash || _prev == Tok::at || _prev == Tok::colons);
                const bool after_value = _has_prev && (_prev == Tok::rparen || _prev == Tok::rbracket || _prev == Tok::literal || _prev == Tok::number);
                if (!_lex(failed)) {
                    return false;
                }
                if (_end) {
                    break;
                }
                switch (_tok.kind) {
                    case Tok::lparen:
                        deepest = std::max(deepest, ++depth);
                        break;
                    case Tok::rparen:
                        depth -= depth > 0;
                        break;
                    case Tok::rbracket:
                        depth -= depth > 0;
                        brackets -= brackets > 0;
                        break;
                    case Tok::lbracket:
                        deepest = std::max(deepest, ++depth);
                        predicates_deepest = std::max(predicates_deepest, ++brackets);
                        ++predicates;
                        code += 2;   // a filter's predicate; the jump past a predicate's code
                        break;
                    case Tok::literal:
                        ++literals;
                        ++code;
                        break;
                    case Tok::number:
                        ++numbers;
                        ++code;
                        break;
                    case Tok::function_name:
                        ++functions;
                        ++code;
                        break;
                    case Tok::multiply:
                    case Tok::eq:
                    case Tok::ne:
                    case Tok::lt:
                    case Tok::le:
                    case Tok::gt:
                    case Tok::ge:
                    case Tok::plus:
                    case Tok::minus:
                    case Tok::pipe:
                        ++code;
                        break;
                    case Tok::op_name:
                        code += _tok.text == "or" || _tok.text == "and" ? 2 : 1;   // the jump and the boolean
                        break;
                    default:
                        break;
                }
                const Tok k = _tok.kind;
                if (k == Tok::name_test || k == Tok::node_type || k == Tok::dot || k == Tok::dotdot || k == Tok::slashslash) {
                    ++steps;
                }
                if (k == Tok::name_test) {
                    names += _tok.text.size();
                }
                const bool path_token = k == Tok::slash || k == Tok::slashslash || k == Tok::dot || k == Tok::dotdot || k == Tok::at
                                        || k == Tok::name_test || k == Tok::node_type || k == Tok::axis_name;
                if (path_token && operand_position && !continues) {
                    ++paths;     // a location path: its start and its steps
                    code += 2;
                } else if ((k == Tok::slash || k == Tok::slashslash) && after_value) {
                    ++paths;     // a filter's steps (or a path's step after a predicate)
                    ++code;
                }
            }
            _i = 0;
            _has_prev = false;
            _end = false;
            _next();
            _d.code.reserve(code);
            _d.fragments.reserve(predicates + 1);
            _d.paths.reserve(paths);
            _d.steps.reserve(steps);
            _d.predicates.reserve(predicates);
            _d.numbers.reserve(numbers);
            _d.literals.reserve(literals);
            _d.names.reserve(names);
            _d.depth = uint32_t(std::min<size_t>(predicates_deepest, UINT32_MAX));
            // the parse's own stacks, each for what its own kind of level
            // holds at most (DESIGN 554: a level of parentheses is its
            // mark alone, 8 bytes, not room for every kind): a mark on
            // _ops for each ( and [; a PathExpr's frame for each
            // predicate and each call, whose PathExpr waits for it, and
            // the one being read; a call's frame, at most as many as
            // there are calls; a kind for each frame. More operators
            // waiting at a level, and their operands, grow by doubling.
            const size_t calls = std::min(functions, deepest);
            const size_t paths_most = predicates_deepest + calls + 1;
            _ops.reserve(deepest + 8);
            _paths.reserve(paths_most);
            _fns.reserve(calls);
            _kinds.reserve(paths_most + calls);
            return _expression(failed);
        }

        bool XPathParser::_fail(error& failed, size_t at, const std::string& words) {
            failed = error(errc::syntax, at, string(words));
            return false;
        }

        bool XPathParser::_lexed() noexcept {
            _prev = _tok.kind;
            _has_prev = true;
            return true;
        }

        void XPathParser::_next() {
            error unused;
            _lex(unused);
        }

        void XPathParser::PathFrame::set_at(size_t at) noexcept {
            at_lo = _lo(at);
            at_hi = _hi(at);
        }

        void XPathParser::_name(uint32_t& at, uint32_t& size, std::string_view name) {
            at = uint32_t(_d.names.size());
            size = uint32_t(name.size());
            _d.names.insert(_d.names.end(), name.begin(), name.end());
        }

        XPathRun::XPathRun(const XPathData& d, const xml& tree, size_t max_nodes) noexcept
        : _d(d), _max(max_nodes) {
            _lay_out(tree);
        }

        auto XPathRun::to_string(const Value& v) const -> std::string {
            return to_string(view(v));
        }

        auto XPathRun::to_string(const View& v) const -> std::string {
            switch (v.type) {
                case XpType::nodes:
                    return v.nodes.empty() ? std::string() : std::string(_string_value(v.nodes[0]));
                case XpType::boolean:
                    return v.boolean ? "true" : "false";
                case XpType::number:
                    return xp_number_text(v.number);
                case XpType::string:
                    return std::string(v.text);
            }
            return {};
        }

        void XPathRun::_settle(size_t to, size_t from) noexcept {
            std::copy(_ns.begin() + ptrdiff_t(from), _ns.end(), _ns.begin() + ptrdiff_t(to));
            _ns.resize(to + (_ns.size() - from));
        }

        void XPathRun::_sort_unique(size_t b) {
            std::sort(_ns.begin() + ptrdiff_t(b), _ns.end());
            _ns.erase(std::unique(_ns.begin() + ptrdiff_t(b), _ns.end()), _ns.end());
        }

        void XPathRun::_first_indexed(ScanFrame& f) {
            const size_t b = _ns.size();
            _first_indexed_walk(f);
            _spend(_ns.size() - b);
        }
    }

    xpath::xpath() noexcept
    : xpath(parse(string("/")).value()) {
    }

    xpath::xpath(const string& expression)
    : xpath(parse(expression).value()) {
    }

    xpath::xpath(const string& expression, const map<string, string>& namespaces)
    : xpath(parse(expression, namespaces).value()) {
    }

    expected<xpath, xpath::error> xpath::parse(const string& expression) noexcept {
        tracked_ptr<detail::XPathData> d = make_tracked<detail::XPathData>();
        d->text = expression;
        detail::XPathParser p(expression.as_string_view(), nullptr, *d);
        error failed;
        if (!p.parse(failed)) {
            return unexpected<error>(std::move(failed));
        }
        xpath x(d);
        return x;
    }

    expected<xpath, xpath::error> xpath::parse(const string& expression, const map<string, string>& namespaces) noexcept {
        tracked_ptr<detail::XPathData> d = make_tracked<detail::XPathData>();
        d->text = expression;
        detail::XPathParser p(expression.as_string_view(), &namespaces, *d);
        error failed;
        if (!p.parse(failed)) {
            return unexpected<error>(std::move(failed));
        }
        xpath x(d);
        return x;
    }

    string xpath::string_of(const xml& tree) const noexcept {
        detail::XPathRun run(*_data, tree);
        const auto v = run.evaluate();
        // a node's string-value or the string made, copied once into the result
        if (v.type == detail::XpType::nodes) {
            return v.nodes.empty() ? string() : string(run.string_value(v.nodes[0]));
        }
        return v.type == detail::XpType::string ? string(v.text) : string(run.to_string(v));
    }

    double xpath::number_of(const xml& tree) const noexcept {
        detail::XPathRun run(*_data, tree);
        return run.to_number(run.evaluate());
    }

    bool xpath::boolean_of(const xml& tree) const noexcept {
        detail::XPathRun run(*_data, tree);
        return detail::XPathRun::to_boolean(run.evaluate());
    }

    xpath::error xpath::_too_many(const options& o) noexcept {
        error e(errc::limit_exceeded, 0, string("the expression visited more than " + std::to_string(o.max_nodes) + " nodes"));
        detail::ErrorAccess::without_place(e);
        return e;
    }

    string xpath::to_string() const noexcept {
        return _data->text;
    }
}
