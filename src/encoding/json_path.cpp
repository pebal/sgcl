//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/json_path.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/parse_stack.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/json_path.h>
#include <sgcl/txt/regex.h>
#include <src/encoding/detail/kind_values.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        bool JsonPathData::singular(const JpQuery& q) const noexcept {
            for (const JpSegment& s : segments_of(q)) {
                if (s.descendant || s.count != 1) {
                    return false;
                }
                auto k = selectors[s.first].kind;
                if (k != JpSelector::Kind::name && k != JpSelector::Kind::index) {
                    return false;
                }
            }
            return true;
        }

        auto IRegexp::translate() -> optional<std::string> {
            if (!_branches() || _i != _p.size()) {
                return nullopt;
            }
            return _out;
        }

        bool IRegexp::_branches() {
            size_t open = 0;
            for (;;) {
                // a branch: its pieces, as far as '|', ')' or the end
                while (_i < _p.size() && _p[_i] != '|' && _p[_i] != ')') {
                    if (_p[_i] == '(') {
                        if (++open > MaxGroups) {
                            return false;
                        }
                        _out += "(?:";
                        ++_i;
                        continue;
                    }
                    if (!_atom() || !_quantifier()) {
                        return false;
                    }
                }
                if (_i < _p.size() && _p[_i] == '|') {
                    _out += '|';
                    ++_i;
                    continue;
                }
                // ')' or the end: the innermost group's branches end
                if (open == 0) {
                    return true;
                }
                if (_i >= _p.size()) {
                    return false;
                }
                _out += ')';
                ++_i;
                --open;
                if (!_quantifier()) {
                    return false;
                }
            }
        }

        bool IRegexp::_quantifier() {
            if (_i >= _p.size()) {
                return true;
            }
            const char c = _p[_i];
            if (c == '*' || c == '+' || c == '?') {
                _out += c;
                ++_i;
                return true;
            }
            if (c == '{') {
                size_t j = _i + 1;
                auto digits = [&] {
                    size_t from = j;
                    while (j < _p.size() && _p[j] >= '0' && _p[j] <= '9') {
                        ++j;
                    }
                    return j > from;
                };
                if (!digits()) {
                    return false;
                }
                if (j < _p.size() && _p[j] == ',') {
                    ++j;
                    digits();
                }
                if (j >= _p.size() || _p[j] != '}') {
                    return false;
                }
                _out.append(_p.substr(_i, j + 1 - _i));
                _i = j + 1;
            }
            return true;
        }

        bool IRegexp::_atom() {
            const char c = _p[_i];
            switch (c) {
                case '.':
                    _out += "[^\\n\\r]";
                    ++_i;
                    return true;
                case '[':
                    return _class();
                case '\\':
                    return _escape(false);
                case '*':
                case '+':
                case '?':
                case '{':
                case '}':
                case ')':
                case ']':
                case '|':
                    return false;
                default:
                    _literal_char();
                    return true;
            }
        }

        void IRegexp::_literal_char() {
            const int n = std::max(1, utf8_sequence(_p.data() + _i, _p.data() + _p.size()));
            const char c = _p[_i];
            if (c == '^' || c == '$' || c == '-' || c == '/') {
                _out += '\\';
            }
            _out.append(_p.substr(_i, size_t(n)));
            _i += size_t(n);
        }

        bool IRegexp::_escape(bool in_class) {
            if (_i + 1 >= _p.size()) {
                return false;
            }
            const char e = _p[_i + 1];
            if (std::string_view("()*+-.?[\\]^{|}").find(e) != std::string_view::npos) {
                _out += '\\';
                _out += e;
                _i += 2;
                return true;
            }
            if (e == 'n' || e == 'r' || e == 't') {
                _out += '\\';
                _out += e;
                _i += 2;
                return true;
            }
            if (e == 'p' || e == 'P') {
                if (_i + 2 >= _p.size() || _p[_i + 2] != '{') {
                    return false;
                }
                size_t close = _p.find('}', _i + 3);
                if (close == std::string_view::npos) {
                    return false;
                }
                std::string_view prop = _p.substr(_i + 3, close - _i - 3);
                static constexpr std::string_view Categories[] = {
                    "L", "Lu", "Ll", "Lt", "Lm", "Lo", "M", "Mn", "Mc", "Me", "N", "Nd", "Nl", "No",
                    "P", "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po", "Z", "Zs", "Zl", "Zp",
                    "S", "Sm", "Sc", "Sk", "So", "C", "Cc", "Cf", "Co", "Cn",
                };
                bool known = false;
                for (auto k : Categories) {
                    known |= k == prop;
                }
                if (!known) {
                    return false;
                }
                (void)in_class;
                _out.append(_p.substr(_i, close + 1 - _i));
                _i = close + 1;
                return true;
            }
            return false;
        }

        bool IRegexp::_class() {
            _out += '[';
            ++_i;
            if (_i < _p.size() && _p[_i] == '^') {
                _out += '^';
                ++_i;
            }
            bool first = true;
            for (;;) {
                if (_i >= _p.size()) {
                    return false;
                }
                const char c = _p[_i];
                if (c == ']' && !first) {
                    _out += ']';
                    ++_i;
                    return true;
                }
                if (c == '[' || c == ']') {
                    return false;
                }
                if (c == '-') {
                    // only first or last
                    if (!first && !(_i + 1 < _p.size() && _p[_i + 1] == ']')) {
                        return false;
                    }
                    _out += "\\-";
                    ++_i;
                    first = false;
                    continue;
                }
                if (c == '\\' && _i + 1 < _p.size() && (_p[_i + 1] == 'p' || _p[_i + 1] == 'P')) {
                    if (!_escape(true)) {
                        return false;
                    }
                    first = false;
                    continue;
                }
                if (!_class_char()) {
                    return false;
                }
                if (_i + 1 < _p.size() && _p[_i] == '-' && _p[_i + 1] != ']') {
                    _out += '-';
                    ++_i;
                    if (_i < _p.size() && (_p[_i] == '[' || _p[_i] == '-')) {
                        return false;
                    }
                    if (!_class_char()) {
                        return false;
                    }
                }
                first = false;
            }
        }

        bool IRegexp::_class_char() {
            if (_i >= _p.size()) {
                return false;
            }
            if (_p[_i] == '\\') {
                if (_i + 1 < _p.size() && (_p[_i + 1] == 'p' || _p[_i + 1] == 'P')) {
                    return false;
                }
                return _escape(true);
            }
            const int n = std::max(1, utf8_sequence(_p.data() + _i, _p.data() + _p.size()));
            if (_p[_i] == '^') {
                _out += '\\';
            }
            _out.append(_p.substr(_i, size_t(n)));
            _i += size_t(n);
            return true;
        }

        optional<txt::regex> iregexp_compile(std::string_view pattern) {
            IRegexp r(pattern);
            auto t = r.translate();
            if (!t) {
                return nullopt;
            }
            auto re = txt::regex::compile(string(*t));
            if (!re) {
                return nullopt;
            }
            return std::move(*re);
        }

        optional<txt::regex> iregexp_compile(std::string_view pattern, size_t max_units, size_t max_steps, txt::detail::RegexCost& cost) {
            cost = txt::detail::RegexCost{};
            IRegexp r(pattern);
            auto t = r.translate();
            if (!t) {
                return nullopt;
            }
            auto re = txt::detail::RegexAccess::compile(string(*t), max_units, max_steps, cost);
            if (!re) {
                return nullopt;
            }
            return std::move(*re);
        }

        bool JsonPathParser::parse(error& failed) {
            if (!utf8_text_valid(_q.data(), _q.data() + _q.size())) {
                return _fail(failed, 0, "invalid UTF-8");
            }
            if (_q.empty() || _q[0] != '$') {
                return _fail(failed, 0, "a query starts with '$'");
            }
            _i = 1;
            _d.top.relative = false;
            _reserve();
            if (!_run(failed)) {
                return false;
            }
            if (_i != _q.size()) {
                return _fail(failed, _i, _q[_i] == ' ' || _q[_i] == '\t' || _q[_i] == '\n' || _q[_i] == '\r'
                    ? "white space after the query" : "expected a segment ('.', '..' or '[')");
            }
            return true;
        }

        void JsonPathParser::_reserve() {
            // What the grammar lets each token make, where it stands (RFC 9535
            // §2.1.1, §2.5, §2.3.5): a token counts only at a place where the
            // grammar allows it, so that a byte reserves no more than a query
            // of those bytes would hold (fix-jsonpath-reserve: '[' and '.'
            // counted wherever they stood reserved 78 and 57 bytes each, a
            // query of 50 000 '[' 3.9 MB a parse, refused at its second byte).
            // A segment starts after $ or @, a segment's ']', a shorthand's
            // name or '*', and is a '[' whose first selector follows (a
            // quote, '*', '?', an index or a slice) or a '.' followed by a
            // name or '*' ('..' with them, or before '['). A selector is
            // read after a counted '[' and after a ',' inside one, an index
            // or a slice its numbers; an operand (a query, a literal, a
            // function) after '?', '(', '!', an operator and a function's
            // ','. Each counted '[' and '(' is a level: one in another is
            // what the parse holds at once. The run nests only through the
            // brackets (a filter's code and the queries in it): the query
            // keeps the depth of the counted '[' alone for the run's frames,
            // a group's or a call's '(' making none (fix-jsonpath-reserve
            // review: a nest of parentheses reserved about 190 bytes a level
            // of run frames it never used)
            enum : uint8_t { Other, Segment, Selector, Operand };
            size_t segments = 0, selectors = 0, slices = 0, queries = 0, filters = 0, code = 0;
            size_t depth = 0, deepest = 0;     // of the counted [ and (
            size_t brackets = 0, deepest_brackets = 0;   // of the counted [ alone (a ']' closes one)
            size_t parens = 0, functions = 0;  // ( of a group, of a call
            // the innermost levels' kinds, a bit each (the first 64; deeper
            // a ',' is taken for a selection's, a call's there reserving one
            // doubling more): a call's ( and a group's (
            uint64_t calls_at = 0, groups_at = 0;
            const size_t n = _q.size();
            auto digit = [](char c) noexcept {
                return c >= '0' && c <= '9';
            };
            auto first = [](char c) noexcept {   // name-first
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || uint8_t(c) >= 0x80;
            };
            auto selector_first = [&](char c) noexcept {
                return c == '\'' || c == '"' || c == '*' || c == '?' || c == ':' || c == '-' || digit(c);
            };
            auto open = [&](bool call, bool group) noexcept {
                if (depth < 64) {
                    const uint64_t bit = uint64_t(1) << depth;
                    calls_at = call ? calls_at | bit : calls_at & ~bit;
                    groups_at = group ? groups_at | bit : groups_at & ~bit;
                }
                deepest = std::max(deepest, ++depth);
                if (!call && !group) {
                    deepest_brackets = std::max(deepest_brackets, ++brackets);
                }
            };
            uint8_t at = Segment;   // after the root's $
            bool pattern = false;   // a call's pattern given as a literal next
            for (size_t i = 1; i < n;) {
                const char c = _q[i];
                if (_blank(c)) {
                    ++i;
                    continue;
                }
                const uint8_t was = at;
                at = Other;
                if (c == '\'' || c == '"') {
                    ++i;
                    while (i < n && _q[i] != c) {
                        i += _q[i] == '\\' ? 2 : 1;
                    }
                    ++i;
                    selectors += was == Selector;          // a name
                    code += was == Operand && !pattern;   // a literal
                    pattern = false;
                    continue;
                }
                if (digit(c) || c == '-' || c == ':') {
                    if (was == Selector) {
                        // an index or a slice: its numbers in slices
                        ++selectors;
                        ++slices;
                        while (i < n && (digit(_q[i]) || _q[i] == '-' || _q[i] == ':' || _blank(_q[i]))) {
                            ++i;
                        }
                        continue;
                    }
                    ++i;
                    while (i < n && (digit(_q[i]) || _q[i] == '-' || _q[i] == '+' || _q[i] == '.' || _q[i] == 'e' || _q[i] == 'E')) {
                        ++i;
                    }
                    code += was == Operand && c != ':';   // a number
                    continue;
                }
                if (first(c)) {
                    const size_t from = i;
                    while (i < n && (first(_q[i]) || digit(_q[i]))) {
                        ++i;
                    }
                    if (was != Operand) {
                        continue;
                    }
                    const std::string_view name = _q.substr(from, i - from);
                    const bool counted = name == "count" || name == "value";   // their query's instruction made theirs
                    if (i < n && _q[i] == '(' && (counted || name == "length" || name == "match" || name == "search")) {
                        code += !counted;   // the call (match's and search's jump past the pattern at their ',')
                        ++functions;
                        open(true, false);
                        ++i;
                        at = Operand;
                        continue;
                    }
                    code += name == "true" || name == "false" || name == "null";
                    continue;
                }
                const bool pair = i + 1 < n && _q[i + 1] == c;   // .. && || ==
                switch (c) {
                    case '$':
                    case '@':
                        if (was == Operand) {
                            ++queries;
                            ++code;   // its test, or its value
                            at = Segment;
                        }
                        break;
                    case '.':
                        if (was == Segment) {
                            size_t j = i + 1 + pair;
                            if (pair && j < n && _q[j] == '[') {
                                at = Segment;   // ..[: the bracket's segment
                                i = j;
                                continue;
                            }
                            if (j < n && (first(_q[j]) || _q[j] == '*')) {
                                ++segments;
                                ++selectors;
                                j += _q[j] == '*';
                                while (j < n && (first(_q[j]) || digit(_q[j]))) {
                                    ++j;
                                }
                                at = Segment;
                            }
                            i = j;
                            continue;
                        }
                        break;
                    case '[': {
                        size_t j = i + 1;
                        while (j < n && _blank(_q[j])) {
                            ++j;
                        }
                        if (was == Segment && j < n && selector_first(_q[j])) {
                            ++segments;
                            if (digit(_q[j]) || _q[j] == '-') {
                                // [index]: the selection read whole, a level
                                // opened and closed
                                size_t k = j + 1;
                                while (k < n && digit(_q[k])) {
                                    ++k;
                                }
                                if (k < n && _q[k] == ']') {
                                    ++selectors;
                                    ++slices;
                                    deepest = std::max(deepest, depth + 1);
                                    deepest_brackets = std::max(deepest_brackets, brackets + 1);
                                    at = Segment;
                                    i = k + 1;
                                    continue;
                                }
                            }
                            open(false, false);
                            at = Selector;
                        }
                        break;
                    }
                    case '*':
                        selectors += was == Selector;
                        break;
                    case '?':
                        if (was == Selector) {
                            ++selectors;
                            ++filters;
                            at = Operand;
                        }
                        break;
                    case ',':
                        if (depth > 0) {
                            const uint64_t bit = depth <= 64 ? uint64_t(1) << (depth - 1) : 0;
                            at = calls_at & bit ? Operand : groups_at & bit ? Other : Selector;
                            if (at == Operand) {
                                // match's or search's pattern: its jump, or,
                                // a literal, neither the jump nor the
                                // literal (the regex compiled once)
                                size_t j = i + 1;
                                while (j < n && _blank(_q[j])) {
                                    ++j;
                                }
                                pattern = j < n && (_q[j] == '\'' || _q[j] == '"');
                                code += !pattern;
                            }
                        }
                        break;
                    case '(':
                        if (was == Operand) {
                            ++parens;
                            open(false, true);
                            at = Operand;
                        }
                        break;
                    case ']':
                        depth -= depth > 0;
                        brackets -= brackets > 0;
                        at = Segment;
                        break;
                    case ')':
                        depth -= depth > 0;
                        break;
                    case '!':
                        if (i + 1 < n && _q[i + 1] == '=') {
                            ++code;   // !=
                            ++i;
                            at = Operand;
                        } else if (was == Operand) {
                            ++code;   // not
                            at = Operand;
                        }
                        break;
                    case '&':
                    case '|':
                    case '=':
                        if (pair) {
                            ++code;   // && || ==
                            ++i;
                            at = Operand;
                        }
                        break;
                    case '<':
                    case '>':
                        ++code;
                        i += i + 1 < n && _q[i + 1] == '=';
                        at = Operand;
                        break;
                    default:
                        break;
                }
                ++i;
            }
            _d.queries.reserve(queries);
            _d.segments.reserve(segments);
            _d.selectors.reserve(selectors);
            _d.slices.reserve(slices);
            _d.fragments.reserve(filters);
            _d.code.reserve(code);
            // the parse's own stacks, each for what its own kind of level
            // holds at most (DESIGN 554: a level of parentheses is its
            // group's frame alone, not room for every kind): the segments
            // and selectors of the queries being read; a group's frame for
            // each level, at most one a filter or a group's (; a query's
            // frame for each level, at most one a query of the text, and
            // the one being read; a call's frame, at most one a call; a
            // kind for each frame
            const size_t groups = std::min(deepest, filters + parens);
            const size_t calls = std::min(functions, deepest);
            const size_t queries_most = std::min(queries, deepest) + 1;
            _segments.reserve(segments);
            _selectors.reserve(selectors);
            _outer.reserve(filters);
            _groups.reserve(groups);
            _queries.reserve(queries_most);
            _fns.reserve(calls);
            _kinds.reserve(groups + queries_most + calls);
            _d.depth = uint32_t(std::min<size_t>(deepest_brackets, UINT32_MAX));
        }

        bool JsonPathParser::_run(error& failed) {
            _kinds.push_back(Kind::query);
            QueryFrame& top = _queries.emplace_back();
            top.top = true;
            while (!_kinds.empty()) {
                bool ok = false;
                switch (_kinds.back()) {
                    case Kind::query:
                        ok = _query(_queries.back(), failed);
                        break;
                    case Kind::group:
                        ok = _group(_groups.back(), failed);
                        break;
                    case Kind::function:
                        ok = _function(_fns.back(), failed);
                        break;
                }
                if (!ok) {
                    return false;
                }
            }
            return true;
        }

        void JsonPathParser::_pop() noexcept {
            switch (_kinds.back()) {
                case Kind::query: _queries.pop_back(); break;
                case Kind::group: _groups.pop_back(); break;
                case Kind::function: _fns.pop_back(); break;
            }
            _kinds.pop_back();
        }

        void JsonPathParser::_emit(JpOp op, uint32_t arg, JpCompare compare) {
            JpCode c;
            c.op = op;
            c.compare = compare;
            c.arg = arg;
            _pending.push_back(c);
        }

        void JsonPathParser::_land(sgcl::detail::ParseStack<uint32_t, 8>& jumps, uint32_t from) noexcept {
            for (size_t k = from; k < jumps.size(); ++k) {
                _pending[jumps[k]].arg = uint32_t(_pending.size() - _fragment);
            }
            jumps.resize(from);
        }

        bool JsonPathParser::_query(QueryFrame& f, error& failed) {
            enum : uint8_t { Segments, Selector, Filter, After };
            for (;;) {
                switch (f.state) {
                    case Segments: {
                        size_t mark = _i;
                        _space();
                        if (_at('[')) {
                            _segments.emplace_back().first = uint32_t(_selectors.size());
                            ++_i;   // [
                            f.state = Selector;
                            continue;
                        }
                        if (_at('.')) {
                            JpSegment& segment = _segments.emplace_back();
                            segment.first = uint32_t(_selectors.size());
                            ++_i;
                            if (_at('.')) {
                                segment.descendant = true;
                                ++_i;
                                if (_at('[')) {
                                    ++_i;
                                    f.state = Selector;
                                    continue;
                                }
                            }
                            JpSelector sel;
                            if (_at('*')) {
                                sel.kind = JpSelector::Kind::wildcard;
                                ++_i;
                            } else {
                                std::string name;
                                if (!_shorthand(name)) {
                                    return _fail(failed, _i, "expected a name or '*' after '.'");
                                }
                                _name(sel, name);
                            }
                            _selectors.push_back(sel);
                            ++_segments.back().count;
                            continue;
                        }
                        _i = mark;
                        return _query_done();
                    }
                    case Selector: {
                        _space();
                        JpSelector sel;
                        bool filter = false;
                        if (!_selector(sel, filter, failed)) {
                            return false;
                        }
                        _selectors.push_back(sel);
                        ++_segments.back().count;
                        if (filter) {
                            // its logical expression: a group of its own
                            f.filter = uint32_t(_selectors.size() - 1);
                            _segments.back().filtered = true;
                            f.state = Filter;
                            _group_begin(true, false);
                            return true;
                        }
                        f.state = After;
                        continue;
                    }
                    case Filter:
                        _selectors[f.filter].filter = _delivered_filter;
                        f.state = After;
                        continue;
                    case After:
                        _space();
                        if (_at(',')) {
                            ++_i;
                            f.state = Selector;
                            continue;
                        }
                        if (_at(']')) {
                            ++_i;
                            f.state = Segments;
                            continue;
                        }
                        return _fail(failed, _i, "expected ',' or ']' after a selector");
                }
            }
        }

        bool JsonPathParser::_query_done() {
            const QueryFrame& f = _queries.back();
            JpQuery q;
            q.relative = f.relative;
            q.first = uint32_t(_d.segments.size());
            q.count = uint32_t(_segments.size() - f.segments);
            const uint32_t moved = uint32_t(_d.selectors.size()) - f.selectors;   // modulo 2^32
            for (size_t k = f.segments; k < _segments.size(); ++k) {
                JpSegment& segment = _d.segments.emplace_back(_segments[k]);
                segment.first += moved;
            }
            _d.selectors.insert(_d.selectors.end(), _selectors.begin() + f.selectors, _selectors.end());
            _segments.resize(f.segments);
            _selectors.resize(f.selectors);
            if (f.top) {
                _d.top = q;
                _pop();
                return true;
            }
            Operand o;
            o.query = true;
            o.singular = _d.singular(q);
            _d.queries.push_back(q);
            _pop();
            o.code = uint32_t(_pending.size());
            _emit(JpOp::test, uint32_t(_d.queries.size() - 1));
            _delivered = o;
            return true;
        }

        bool JsonPathParser::_shorthand(std::string& name) {
            size_t from = _i;
            while (_i < _q.size()) {
                const char c = _q[_i];
                const bool first = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || uint8_t(c) >= 0x80;
                const bool digit = c >= '0' && c <= '9';
                if (!(first || (digit && _i > from))) {
                    break;
                }
                ++_i;
            }
            if (_i == from) {
                return false;
            }
            name.assign(_q.substr(from, _i - from));
            return true;
        }

        bool JsonPathParser::_selector(JpSelector& sel, bool& filter, error& failed) {
            if (_i >= _q.size()) {
                return _fail(failed, _i, "expected a selector");
            }
            const char c = _q[_i];
            if (c == '\'' || c == '"') {
                sel.kind = JpSelector::Kind::name;
                std::string name;
                if (!_string(name, failed)) {
                    return false;
                }
                _name(sel, name);
                return true;
            }
            if (c == '*') {
                sel.kind = JpSelector::Kind::wildcard;
                ++_i;
                return true;
            }
            if (c == '?') {
                // its logical expression follows (_query: a group)
                ++_i;
                _space();
                sel.kind = JpSelector::Kind::filter;
                filter = true;
                return true;
            }
            if (c == ':' || c == '-' || (c >= '0' && c <= '9')) {
                // an index, or a slice: its numbers in the data's slices
                JpSlice sl;
                bool has_a = false;
                if (c != ':') {
                    if (!_int(sl.index, failed)) {
                        return false;
                    }
                    has_a = true;
                    _space();
                    if (!_at(':')) {
                        sel.kind = JpSelector::Kind::index;
                        sel.filter = uint32_t(_d.slices.size());
                        _d.slices.push_back(sl);
                        return true;
                    }
                }
                sel.kind = JpSelector::Kind::slice;
                sel.has_start = has_a;
                ++_i;   // :
                _space();
                if (_i < _q.size() && (_q[_i] == '-' || (_q[_i] >= '0' && _q[_i] <= '9'))) {
                    if (!_int(sl.end, failed)) {
                        return false;
                    }
                    sel.has_end = true;
                    _space();
                }
                if (_at(':')) {
                    ++_i;
                    _space();
                    if (_i < _q.size() && (_q[_i] == '-' || (_q[_i] >= '0' && _q[_i] <= '9'))) {
                        if (!_int(sl.step, failed)) {
                            return false;
                        }
                    }
                }
                sel.filter = uint32_t(_d.slices.size());
                _d.slices.push_back(sl);
                return true;
            }
            return _fail(failed, _i, "expected a selector: a name in quotes, '*', an index, a slice or a filter");
        }

        bool JsonPathParser::_int(int64_t& v, error& failed) {
            const size_t from = _i;
            bool negative = false;
            if (_at('-')) {
                negative = true;
                ++_i;
            }
            if (_i >= _q.size() || _q[_i] < '0' || _q[_i] > '9') {
                return _fail(failed, from, "expected an integer");
            }
            if (_q[_i] == '0') {
                ++_i;
                if (negative || (_i < _q.size() && _q[_i] >= '0' && _q[_i] <= '9')) {
                    return _fail(failed, from, "an integer with a leading zero, or -0");
                }
                v = 0;
                return true;
            }
            int64_t x = 0;
            while (_i < _q.size() && _q[_i] >= '0' && _q[_i] <= '9') {
                x = x * 10 + (_q[_i] - '0');
                if (x > MaxInt) {
                    return _fail(failed, from, "an integer past I-JSON's range (2^53 - 1)");
                }
                ++_i;
            }
            v = negative ? -x : x;
            return true;
        }

        bool JsonPathParser::_string(std::string& out, error& failed) {
            const char quote = _q[_i];
            const size_t from = _i;
            ++_i;
            for (;;) {
                if (_i >= _q.size()) {
                    failed = error(errc::unexpected_end, _q.size(), string("a string without its closing quote"));
                    return false;
                }
                const char c = _q[_i];
                if (c == quote) {
                    ++_i;
                    return true;
                }
                if (uint8_t(c) < 0x20) {
                    return _fail(failed, _i, "a control character in a string");
                }
                if (c != '\\') {
                    out += c;
                    ++_i;
                    continue;
                }
                if (_i + 1 >= _q.size()) {
                    failed = error(errc::unexpected_end, _q.size(), string("a string without its closing quote"));
                    return false;
                }
                const char e = _q[_i + 1];
                _i += 2;
                switch (e) {
                    case 'b': out += '\b'; continue;
                    case 'f': out += '\f'; continue;
                    case 'n': out += '\n'; continue;
                    case 'r': out += '\r'; continue;
                    case 't': out += '\t'; continue;
                    case '/': out += '/'; continue;
                    case '\\': out += '\\'; continue;
                    case 'u': {
                        uint32_t u = 0;
                        if (!_hex4(u)) {
                            return _fail(failed, _i - 2, "\\u needs four hexadecimal digits");
                        }
                        if (u >= 0xD800 && u <= 0xDBFF) {
                            uint32_t lo = 0;
                            if (!(_i + 1 < _q.size() && _q[_i] == '\\' && _q[_i + 1] == 'u')) {
                                return _fail(failed, _i - 6, "a high surrogate without its low one");
                            }
                            _i += 2;
                            if (!_hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) {
                                return _fail(failed, _i - 2, "a high surrogate without its low one");
                            }
                            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                        } else if (u >= 0xDC00 && u <= 0xDFFF) {
                            return _fail(failed, _i - 6, "a low surrogate alone");
                        }
                        _utf8(out, u);
                        continue;
                    }
                    default:
                        if (e == quote) {
                            out += e;
                            continue;
                        }
                        (void)from;
                        return _fail(failed, _i - 2, "an escape a string of JSONPath has not");
                }
            }
        }

        bool JsonPathParser::_hex4(uint32_t& u) {
            if (_i + 4 > _q.size()) {
                return false;
            }
            u = 0;
            for (int k = 0; k < 4; ++k) {
                const char h = _q[_i + size_t(k)];
                int d = h >= '0' && h <= '9' ? h - '0' : (h | 0x20) >= 'a' && (h | 0x20) <= 'f' ? (h | 0x20) - 'a' + 10 : -1;
                if (d < 0) {
                    return false;
                }
                u = u << 4 | uint32_t(d);
            }
            _i += 4;
            return true;
        }

        void JsonPathParser::_utf8(std::string& out, uint32_t u) {
            if (u < 0x80) {
                out += char(u);
            } else if (u < 0x800) {
                out += char(0xC0 | (u >> 6));
                out += char(0x80 | (u & 0x3F));
            } else if (u < 0x10000) {
                out += char(0xE0 | (u >> 12));
                out += char(0x80 | ((u >> 6) & 0x3F));
                out += char(0x80 | (u & 0x3F));
            } else {
                out += char(0xF0 | (u >> 18));
                out += char(0x80 | ((u >> 12) & 0x3F));
                out += char(0x80 | ((u >> 6) & 0x3F));
                out += char(0x80 | (u & 0x3F));
            }
        }

        void JsonPathParser::_group_begin(bool filter, bool negate) {
            _kinds.push_back(Kind::group);
            GroupFrame& g = _groups.emplace_back();
            g.filter_group = filter;
            g.negate = negate;
            g.ands = uint32_t(_ands.size());
            g.ors = uint32_t(_ors.size());
            if (filter) {
                _outer.push_back(_fragment);
                _fragment = uint32_t(_pending.size());
            }
        }

        bool JsonPathParser::_group(GroupFrame& f, error& failed) {
            enum : uint8_t { Basic, Not, Left, Right, After };
            for (;;) {
                switch (f.state) {
                    case Basic:
                        if (_at('!')) {
                            f.set_at(_i);
                            ++_i;
                            _space();
                            if (_at('(')) {
                                f.state = After;
                                ++_i;   // (
                                _space();
                                _group_begin(false, true);
                                return true;
                            }
                            f.state = Not;
                            return _operand(failed);
                        }
                        if (_at('(')) {
                            f.state = After;
                            ++_i;   // (
                            _space();
                            _group_begin(false, false);
                            return true;
                        }
                        f.set_at(_i);
                        f.state = Left;
                        return _operand(failed);
                    case Not:
                        if (!_test(_delivered, f.at(), failed)) {
                            return false;
                        }
                        _emit(JpOp::not_);
                        f.state = After;
                        continue;
                    case Left: {
                        const size_t after = _i;
                        _space();
                        JpCompare op;
                        if (_comparison(op)) {
                            if (!_comparable(_delivered, f.at(), failed)) {
                                return false;
                            }
                            _space();
                            f.set_at(_i);   // the left one's place is no longer asked
                            f.compare = op;
                            f.state = Right;
                            return _operand(failed);
                        }
                        _i = after;
                        if (!_test(_delivered, f.at(), failed)) {
                            return false;
                        }
                        f.state = After;
                        continue;
                    }
                    case Right:
                        if (!_comparable(_delivered, f.at(), failed)) {
                            return false;
                        }
                        _emit(JpOp::compare, 0, f.compare);
                        f.state = After;
                        continue;
                    case After:
                        _space();
                        if (_i + 1 < _q.size() && _q[_i] == '&' && _q[_i + 1] == '&') {
                            _i += 2;
                            _space();
                            _ands.push_back(uint32_t(_pending.size()));
                            _emit(JpOp::and_jump);
                            f.state = Basic;
                            continue;
                        }
                        // the conjunction ends: its jumps land here
                        _land(_ands, f.ands);
                        _space();
                        if (_i + 1 < _q.size() && _q[_i] == '|' && _q[_i + 1] == '|') {
                            _i += 2;
                            _space();
                            _ors.push_back(uint32_t(_pending.size()));
                            _emit(JpOp::or_jump);
                            f.state = Basic;
                            continue;
                        }
                        _land(_ors, f.ors);
                        return _group_done(failed);
                }
            }
        }

        bool JsonPathParser::_group_done(error& failed) {
            const GroupFrame& g = _groups.back();
            if (g.filter_group) {
                JpFragment x;
                x.begin = uint32_t(_d.code.size());
                _d.code.insert(_d.code.end(), _pending.begin() + _fragment, _pending.end());
                x.end = uint32_t(_d.code.size());
                _pending.resize(_fragment);
                _fragment = _outer.back();
                _outer.pop_back();
                _d.fragments.push_back(x);
                _pop();
                _delivered_filter = uint32_t(_d.fragments.size() - 1);
                return true;
            }
            _space();
            if (!_at(')')) {
                return _fail(failed, _i, "expected ')'");
            }
            ++_i;
            const bool negate = g.negate;
            _pop();
            if (negate) {
                _emit(JpOp::not_);
            }
            return true;
        }

        bool JsonPathParser::_comparison(JpCompare& op) noexcept {
            if (_i + 1 < _q.size()) {
                std::string_view two = _q.substr(_i, 2);
                if (two == "==") {
                    op = JpCompare::eq;
                } else if (two == "!=") {
                    op = JpCompare::ne;
                } else if (two == "<=") {
                    op = JpCompare::le;
                } else if (two == ">=") {
                    op = JpCompare::ge;
                } else {
                    goto one;
                }
                _i += 2;
                return true;
            }
        one:
            if (_at('<')) {
                op = JpCompare::lt;
            } else if (_at('>')) {
                op = JpCompare::gt;
            } else {
                return false;
            }
            ++_i;
            return true;
        }

        bool JsonPathParser::_comparable(const Operand& o, size_t at, error& failed) {
            if (o.literal || (o.query && o.singular) || (o.function && o.type == Type::value)) {
                if (o.query) {
                    _pending[o.code].op = JpOp::value;
                }
                return true;
            }
            if (o.query) {
                return _fail(failed, at, "a query that may select more than one node compared (only names and indexes are singular)");
            }
            return _fail(failed, at, "a function that gives no value compared");
        }

        bool JsonPathParser::_test(const Operand& o, size_t at, error& failed) {
            if (o.query || (o.function && o.type != Type::value)) {
                return true;
            }
            if (o.literal) {
                return _fail(failed, at, "a literal alone in a filter: compare it");
            }
            return _fail(failed, at, "a function that gives a value used as a test: compare it");
        }

        bool JsonPathParser::_operand(error& failed) {
            if (_i >= _q.size()) {
                failed = error(errc::unexpected_end, _i, string("unexpected end of the query in a filter"));
                return false;
            }
            const char c = _q[_i];
            Operand o;
            if (c == '@' || c == '$') {
                _kinds.push_back(Kind::query);
                QueryFrame& f = _queries.emplace_back();
                f.relative = c == '@';
                f.segments = uint32_t(_segments.size());
                f.selectors = uint32_t(_selectors.size());
                ++_i;
                return true;
            }
            if (c == '\'' || c == '"') {
                std::string s;
                if (!_string(s, failed)) {
                    return false;
                }
                _literal(o, json(string(s)));
            } else if (c == '-' || (c >= '0' && c <= '9')) {
                if (!_number(o, failed)) {
                    return false;
                }
            } else if (c >= 'a' && c <= 'z') {
                const size_t from = _i;
                while (_i < _q.size() && ((_q[_i] >= 'a' && _q[_i] <= 'z') || (_q[_i] >= '0' && _q[_i] <= '9') || _q[_i] == '_')) {
                    ++_i;
                }
                std::string_view name = _q.substr(from, _i - from);
                if (_at('(')) {
                    return _function_begin(name, from, failed);
                }
                if (name == "true") {
                    _literal(o, json(true));
                } else if (name == "false") {
                    _literal(o, json(false));
                } else if (name == "null") {
                    _literal(o, json());
                } else {
                    return _fail(failed, from, "expected a literal, a query or a function");
                }
            } else {
                return _fail(failed, _i, "expected a literal, a query or a function");
            }
            _delivered = o;
            return true;
        }

        bool JsonPathParser::_literal(Operand& o, json v) {
            _d.literals.push_back(std::move(v));
            o.ref = uint32_t(_d.literals.size() - 1);
            o.code = uint32_t(_pending.size());
            o.literal = true;
            _emit(JpOp::literal, o.ref);
            return true;
        }

        bool JsonPathParser::_number(Operand& o, error& failed) {
            const size_t from = _i;
            if (_at('-')) {
                ++_i;
            }
            if (_i >= _q.size() || _q[_i] < '0' || _q[_i] > '9') {
                return _fail(failed, from, "expected a number");
            }
            if (_q[_i] == '0') {
                ++_i;
                if (_i < _q.size() && _q[_i] >= '0' && _q[_i] <= '9') {
                    return _fail(failed, from, "a number with a leading zero");
                }
            } else {
                while (_i < _q.size() && _q[_i] >= '0' && _q[_i] <= '9') {
                    ++_i;
                }
            }
            if (_at('.')) {
                ++_i;
                const size_t f = _i;
                while (_i < _q.size() && _q[_i] >= '0' && _q[_i] <= '9') {
                    ++_i;
                }
                if (_i == f) {
                    return _fail(failed, _i, "a number without the digits after its point");
                }
            }
            if (_at('e') || _at('E')) {
                ++_i;
                if (_at('+') || _at('-')) {
                    ++_i;
                }
                const size_t f = _i;
                while (_i < _q.size() && _q[_i] >= '0' && _q[_i] <= '9') {
                    ++_i;
                }
                if (_i == f) {
                    return _fail(failed, _i, "a number without the digits of its exponent");
                }
            }
            auto v = json::parse(string(_q.substr(from, _i - from)));
            if (!v) {
                failed = error(errc::out_of_range, from, string("a number out of range"));
                return false;
            }
            return _literal(o, std::move(*v));
        }

        bool JsonPathParser::_function_begin(std::string_view name, size_t at, error& failed) {
            JpFunction f;
            Type params[2] = {Type::value, Type::value};
            Type result;
            size_t count = 1;
            if (name == "length") {
                f = JpFunction::length;
                params[0] = Type::value;
                result = Type::value;
            } else if (name == "count") {
                f = JpFunction::count;
                params[0] = Type::nodes;
                result = Type::value;
            } else if (name == "match" || name == "search") {
                f = name == "match" ? JpFunction::match : JpFunction::search;
                params[0] = params[1] = Type::value;
                count = 2;
                result = Type::logical;
            } else if (name == "value") {
                f = JpFunction::value;
                params[0] = Type::nodes;
                result = Type::value;
            } else {
                return _fail(failed, at, "a function RFC 9535 has not (length, count, match, search, value)");
            }
            ++_i;   // (
            _kinds.push_back(Kind::function);
            FnFrame& g = _fns.emplace_back();
            g.fn = f;
            g.params[0] = params[0];
            g.params[1] = params[1];
            g.result = result;
            g.count = uint8_t(count);
            return true;
        }

        bool JsonPathParser::_function(FnFrame& f, error& failed) {
            enum : uint8_t { Arg, Given };
            for (;;) {
                switch (f.state) {
                    case Arg:
                        if (f.k == f.count) {
                            _space();
                            if (!_at(')')) {
                                return _fail(failed, _i, "expected ')' after the arguments");
                            }
                            ++_i;
                            return _function_done(failed);
                        }
                        _space();
                        if (f.k > 0) {
                            if (!_at(',')) {
                                return _fail(failed, _i, "expected ',' and the next argument");
                            }
                            ++_i;
                            _space();
                            f.text_jump = uint32_t(_pending.size());
                            _emit(JpOp::text_jump);
                        }
                        f.arg_at = _i;
                        f.state = Given;
                        return _operand(failed);
                    case Given: {
                        const Operand& a = _delivered;
                        const Type param = f.params[f.k];
                        if (param == Type::value && !(a.literal || (a.query && a.singular) || (a.function && a.type == Type::value))) {
                            return _fail(failed, f.arg_at, a.query ? "an argument of a value that may be more than one node (only names and indexes are singular)"
                                                                   : "an argument that is no value");
                        }
                        if (param == Type::nodes && !(a.query || (a.function && a.type == Type::nodes))) {
                            return _fail(failed, f.arg_at, "an argument that is no query");
                        }
                        if (a.query) {
                            _pending[a.code].op = f.fn == JpFunction::count ? JpOp::count : JpOp::value;
                        }
                        f.args[f.k] = a;
                        ++f.k;
                        f.state = Arg;
                        continue;
                    }
                }
            }
        }

        bool JsonPathParser::_function_done(error& failed) {
            const FnFrame& f = _fns.back();
            Operand o;
            o.function = true;
            o.type = f.result;
            o.code = 0;
            if (f.fn == JpFunction::length) {
                _emit(JpOp::length);
            } else if (f.fn == JpFunction::match || f.fn == JpFunction::search) {
                const bool match = f.fn == JpFunction::match;
                // a pattern given as a literal: compiled once
                int32_t regex = -1;
                if (f.args[1].literal) {
                    const json& p = _d.literals[f.args[1].ref];
                    if (auto s = encoding::detail::string_of(p)) {
                        // the same text compiled once a query (the view is
                        // the literal's, kept in _d); the programs' sum
                        // within _pattern_budget
                        const std::string_view text = s->as_string_view();
                        const auto known = _patterns.insert(text, _d.regexes.size());
                        if (known.inserted) {
                            // compiled under what is left of the budget:
                            // its program, instructions and classes' bytes
                            // (fix-regex-class-memory), counted off its tree
                            // first, and one past what is left refused before
                            // any of it is written (fix-jsonpath-repeat); its
                            // compile's steps stopped where the steps' budget
                            // is. Past txt::regex's own ceilings it is no
                            // program, wherever it stands in the query
                            const size_t left = _pattern_budget() - _pattern_units;
                            const size_t steps_left = _step_budget() - _pattern_steps;
                            txt::detail::RegexCost cost;
                            optional<txt::regex> re = iregexp_compile(text, left, steps_left, cost);
                            _pattern_steps += cost.steps < steps_left ? cost.steps : steps_left;
                            if (cost.over) {
                                const bool by_steps = cost.units <= left;
                                failed = error(errc::limit_exceeded, f.arg_at,
                                               string(by_steps ? "the query's patterns take more than " + std::to_string(_step_budget()) +
                                                                     " steps to compile (1 100 000 and 64 a byte of the query)"
                                                               : "the query's patterns compile to more than " + std::to_string(_pattern_budget()) +
                                                                     " instructions (20 000 and 2 a byte of the query; a class counted by its bytes, 16 an instruction)"));
                                return false;
                            }
                            _pattern_units += re ? cost.units : 0;   // past txt::regex's own ceilings: no program, a pattern that matches nothing
                            _d.regexes.push_back(std::move(re));
                        }
                        regex = int32_t(known.value);
                    }
                }
                if (regex >= 0) {
                    _pending.resize(f.text_jump);   // the jump and the pattern's literal
                    _emit(match ? JpOp::match_re : JpOp::search_re, uint32_t(regex));
                } else {
                    _emit(match ? JpOp::match : JpOp::search);
                    _pending[f.text_jump].arg = uint32_t(_pending.size() - _fragment);
                }
            }
            _pop();
            _delivered = o;
            return true;
        }

        void jp_path_name(std::string& p, std::string_view name) {
            static constexpr char Hex[] = "0123456789abcdef";
            p += "['";
            for (char c : name) {
                switch (c) {
                    case '\b': p += "\\b"; break;
                    case '\f': p += "\\f"; break;
                    case '\n': p += "\\n"; break;
                    case '\r': p += "\\r"; break;
                    case '\t': p += "\\t"; break;
                    case '\'': p += "\\'"; break;
                    case '\\': p += "\\\\"; break;
                    default:
                        if (uint8_t(c) < 0x20) {
                            p += "\\u00";
                            p += Hex[uint8_t(c) >> 4];
                            p += Hex[uint8_t(c) & 15];
                        } else {
                            p += c;
                        }
                }
            }
            p += "']";
        }

        void JsonPathRun::query(const JpQuery& q, const json& start, std::string start_path, vector<JpNode>& out) {
            if (_over) {
                return;
            }
            if (_d.depth >= 16) {
                // a query and a filter's code a level of filters, at
                // once: room for them made once, not doubled
                const size_t n = size_t(_d.depth) + 1;
                _kinds.reserve(2 * n);
                _queries.reserve(n);
                _codes.reserve(n);
                _lists.reserve(2 * n);
                _stack.reserve(n);
            }
            _call_query(q, start, std::move(start_path), _paths);
            _run();
            if (_over) {
                return;
            }
            for (size_t k = _result; k < _lists.size(); ++k) {   // the nodes the query that ended left
                out.push_back(std::move(_lists[k]));
            }
            _lists.resize(_result);
        }

        void JsonPathRun::_call_query(const JpQuery& q, json start, std::string start_path, bool paths) {
            _kinds.push_back(Kind::query);
            QueryFrame& f = _queries.emplace_back();
            f.q = &q;
            f.paths = paths;
            f.now_b = _lists.size();
            _lists.push_back(JpNode{std::move(start), std::move(start_path)});
            f.next_b = _lists.size();
        }

        void JsonPathRun::_pop_frame() noexcept {
            if (_kinds.back() == Kind::query) {
                _queries.pop_back();
            } else {
                _codes.pop_back();
            }
            _kinds.pop_back();
        }

        void JsonPathRun::_run() {
            while (!_kinds.empty() && !_over) {
                if (_kinds.back() == Kind::query) {
                    _query();
                } else {
                    _code();
                }
            }
            if (_over) {
                _kinds.clear();
                _queries.clear();
                _codes.clear();
                _lists.clear();
                _todo.clear();
                _sp = 0;
            }
        }

        void JsonPathRun::_segment_done(QueryFrame& f) {
            for (size_t k = f.next_b; k < _lists.size(); ++k) {
                _lists[f.now_b + (k - f.next_b)] = std::move(_lists[k]);
            }
            _lists.resize(f.now_b + (_lists.size() - f.next_b));
            f.next_b = _lists.size();
            ++f.k;
        }

        void JsonPathRun::_query() {
            QueryFrame& f = _queries.back();   // a code frame is pushed over it, never a query frame
            for (;;) {
                switch (f.state) {
                    case Segment: {
                        if (f.k == f.q->count || f.now_b == f.next_b) {
                            _result = f.now_b;
                            _pop_frame();
                            return;
                        }
                        const JpSegment& s = _d.segments[f.q->first + f.k];
                        if (!s.filtered) {
                            for (size_t i = f.now_b; i < f.next_b; ++i) {
                                // the node's value and path copied: the
                                // selection grows _lists
                                const json v = _lists[i].value;
                                const std::string path = f.paths ? _lists[i].path : std::string();
                                if (s.descendant) {
                                    if (!_descend(s, v, path, f.paths)) {   // counts its own
                                        return;
                                    }
                                    continue;
                                }
                                _select_plain(s, v, path, f.paths);   // counts what it selects, as it selects it
                                if (_over) {
                                    return;
                                }
                            }
                            _segment_done(f);
                            continue;
                        }
                        f.n = 0;
                        f.state = Node;
                        continue;
                    }
                    case Node: {
                        if (f.now_b + f.n == f.next_b) {
                            _segment_done(f);
                            f.state = Segment;
                            continue;
                        }
                        if (_d.segments[f.q->first + f.k].descendant) {
                            f.todo_b = _todo.size();
                            if (f.paths) {
                                _walk_start(_lists[f.now_b + f.n].path);
                            }
                            _todo.push_back(JpCursor{_lists[f.now_b + f.n].value});
                            f.state = Visit;
                            continue;
                        }
                        f.descendant = false;
                        f.selector = 0;
                        f.element = 0;
                        f.after = AfterNode;
                        f.state = Select;
                        continue;
                    }
                    case AfterNode:   // what the node's selectors selected is counted as it was made
                        ++f.n;
                        f.state = Node;
                        continue;
                    case Descend:
                        // _descend's walk, a node's filters run between
                        // its steps; the node visited is the last of _todo
                        if (!_next_child(f.todo_b, f.paths)) {
                            ++f.n;
                            f.state = Node;
                            continue;
                        }
                        f.state = Visit;
                        continue;
                    case Visit:
                        f.descendant = true;
                        f.selector = 0;
                        f.element = 0;
                        f.after = AfterDescend;
                        f.state = Select;
                        continue;
                    case AfterDescend: {
                        if (!_spend(1)) {   // the node visited (what it selected counted as made)
                            return;
                        }
                        f.state = Descend;
                        continue;
                    }
                    case Select:
                        if (!_select(f)) {
                            return;   // a filter's code runs for an element
                        }
                        f.state = f.after;
                        continue;
                    case Filtered: {
                        // the filter's answer for the element on the stack
                        const bool keep = _stack[_sp - 1].logical;
                        --_sp;
                        if (keep) {
                            if (!_spend(1)) {   // counted before it is made
                                return;
                            }
                            const json& v = _subject_value(f);
                            const std::string& path = _subject_path(f);
                            if (v.is_array()) {
                                JpNode e{JsonAccess::child(v, f.element), _child_path(f.paths, path, f.element)};
                                _lists.push_back(std::move(e));
                            } else {
                                JpNode e{JsonAccess::child(v, f.element), _child_path(f.paths, path, JsonAccess::key(v, f.element))};
                                _lists.push_back(std::move(e));
                            }
                        }
                        ++f.element;
                        f.state = Select;
                        continue;
                    }
                }
            }
        }

        bool JsonPathRun::_descend(const JpSegment& s, const json& v, const std::string& path, bool paths) {
            const size_t base = _todo.size();
            if (paths) {
                _walk_start(path);
            }
            _todo.push_back(JpCursor{v});
            do {
                // the node visited is the last of _todo (the selection
                // grows _lists only, counting each node as it makes it);
                // _walk_path is unread without paths
                _select_plain(s, _todo[_todo.size() - 1].value, _walk_path, paths);
                if (_over || !_spend(1)) {   // and the node visited
                    return false;
                }
            } while (_next_child(base, paths));
            return true;
        }

        bool JsonPathRun::_next_child(size_t base, bool paths) {
            while (_todo.size() > base) {
                JpCursor& top = _todo[_todo.size() - 1];
                if (top.next < top.value.size()) {
                    const size_t i = top.next++;
                    // the child by reference, no slice of the parent per child
                    json child = JsonAccess::child(top.value, i);
                    if (paths) {
                        _walk_visit(_todo.size() - base, top.value, i);
                    }
                    _todo.push_back(JpCursor{std::move(child)});   // top is gone past here
                    return true;
                }
                _todo.pop_back();
            }
            return false;
        }

        void JsonPathRun::_walk_start(const std::string& path) {
            _walk_path.assign(path);
            _walk_ends.clear();
            _walk_ends.push_back(path.size());
        }

        void JsonPathRun::_walk_visit(size_t level, const json& parent, size_t i) {
            // the levels below the parent's are the paths of nodes already
            // visited (the walk goes depth first): cut, then the step
            _walk_path.resize(_walk_ends[level - 1]);
            _walk_ends.resize(level);
            if (parent.is_array()) {
                jp_path_index(_walk_path, i);
            } else {
                jp_path_name(_walk_path, JsonAccess::key(parent, i));
            }
            _walk_ends.push_back(_walk_path.size());
        }

        namespace {
            // p, with room for `more` bytes past it asked at once: a copy
            // where the whole fits the string itself (no allocation),
            // else a block of the size (a copy and an append took the
            // copy's size, then twice it: the paths' bytes doubled)
            std::string jp_path_with_room(const std::string& p, size_t more) {
                constexpr size_t Inline = std::string().capacity();   // the string's own room
                if (p.size() + more <= Inline) {
                    return p;
                }
                std::string c;
                c.reserve(p.size() + more);
                c.append(p);
                return c;
            }
        }

        auto JsonPathRun::_child_path(bool paths, const std::string& p, size_t i) -> std::string {
            if (!paths || _over) {
                return {};
            }
            char step[24];   // [ 20 digits ]
            step[0] = '[';
            char* e = std::to_chars(step + 1, step + sizeof step - 1, i).ptr;
            *e++ = ']';
            const size_t n = size_t(e - step);
            std::string c = jp_path_with_room(p, n);
            c.append(step, n);
            _charge_path(c.size());
            return c;
        }

        auto JsonPathRun::_child_path(bool paths, const std::string& p, std::string_view name) -> std::string {
            if (!paths || _over) {
                return {};
            }
            std::string c = jp_path_with_room(p, name.size() + 4);   // ['name']: exact but for escapes
            jp_path_name(c, name);
            _charge_path(c.size());
            return c;
        }

        void JsonPathRun::_select_one(const JpSelector& sel, const json& v, const std::string& path, bool paths) {
            switch (sel.kind) {
                case JpSelector::Kind::name: {
                    if (v.is_object()) {
                        const std::string_view name = _d.name(sel);
                        if (const json* m = JsonAccess::find(v, name)) {
                            if (_spend(1)) {
                                _lists.push_back(JpNode{*m, _child_path(paths, path, name)});
                            }
                        }
                    }
                    return;
                }
                case JpSelector::Kind::wildcard:
                    if (v.is_array()) {
                        // the children counted before they are made, each
                        // selector's as it runs (fix-fuzz-five 1: an
                        // array's 4 134 were put on the list before they
                        // were counted, and $[*,*,...] made W times them,
                        // the review's B1); within it, a path past the
                        // bound is not made either (_child_path), and the
                        // run stops after the loop
                        if (!_spend(v.size())) {
                            return;
                        }
                        size_t i = 0;
                        for (const json& e : v.elements()) {
                            _lists.push_back(JpNode{e, _child_path(paths, path, i++)});
                        }
                    } else if (v.is_object()) {
                        if (!_spend(v.size())) {
                            return;
                        }
                        for (const auto& m : v.members()) {
                            _lists.push_back(JpNode{m.value, _child_path(paths, path, m.key.as_string_view())});
                        }
                    }
                    return;
                case JpSelector::Kind::index:
                    if (v.is_array()) {
                        const int64_t len = int64_t(v.size());
                        const int64_t index = _d.slice_of(sel).index;
                        const int64_t i = index < 0 ? len + index : index;
                        if (i >= 0 && i < len && _spend(1)) {
                            _lists.push_back(JpNode{v[size_t(i)], _child_path(paths, path, size_t(i))});
                        }
                    }
                    return;
                case JpSelector::Kind::slice:
                    if (v.is_array()) {
                        _slice(sel, v, path, paths);
                    }
                    return;
                case JpSelector::Kind::filter:
                    return;
            }
        }

        bool JsonPathRun::_select(QueryFrame& f) {
            const JpSegment& s = _d.segments[f.q->first + f.k];
            const std::span<const JpSelector> selectors = _d.selectors_of(s);
            for (; f.selector < selectors.size(); ++f.selector, f.element = 0) {
                const JpSelector& sel = selectors[f.selector];
                if (sel.kind != JpSelector::Kind::filter) {
                    // the node's value and path copied where the selection,
                    // which grows _lists, could move them; the walk's buffer
                    // stays where it is
                    const json v = _subject_value(f);
                    std::string copied;
                    if (f.paths && !f.descendant) {
                        copied = _lists[f.now_b + f.n].path;
                    }
                    _select_one(sel, v, f.descendant ? _walk_path : copied, f.paths);
                    if (_over) {
                        return false;   // the run stops (_run): no selector after the bound
                    }
                    continue;
                }
                const json& v = _subject_value(f);
                if ((v.is_array() || v.is_object()) && f.element < v.size()) {
                    // each element a filter tests counts 1, as an XPath
                    // predicate's evaluation does: a test that keeps
                    // nothing cost nothing, and filters from the root one
                    // inside another, $[?$[?$[?1==2]]], ran K^d of them
                    // under any bound (the review's B5: 3.5 s for 100
                    // elements and four levels, max_nodes 1 000 never met)
                    if (!_spend(1)) {
                        return false;   // the run stops (_run)
                    }
                    f.state = Filtered;
                    _call_code(sel.filter);
                    return false;
                }
            }
            return true;
        }

        void JsonPathRun::_slice(const JpSelector& sel, const json& v, const std::string& path, bool paths) {
            const JpSlice& sl = _d.slice_of(sel);
            const int64_t len = int64_t(v.size());
            const int64_t step = sl.step;
            if (step == 0) {
                return;
            }
            auto normalize = [&](int64_t i) { return i >= 0 ? i : len + i; };
            int64_t start = sel.has_start ? normalize(sl.index) : (step > 0 ? 0 : len - 1);
            int64_t end = sel.has_end ? normalize(sl.end) : (step > 0 ? len : -len - 1);
            int64_t lower, upper;
            if (step > 0) {
                lower = std::min(std::max(start, int64_t(0)), len);
                upper = std::min(std::max(end, int64_t(0)), len);
                if (lower < upper && !_spend(size_t((upper - lower - 1) / step + 1))) {
                    return;
                }
                for (int64_t i = lower; i < upper; i += step) {
                    _lists.push_back(JpNode{v[size_t(i)], _child_path(paths, path, size_t(i))});
                }
            } else {
                upper = std::min(std::max(start, int64_t(-1)), len - 1);
                lower = std::min(std::max(end, int64_t(-1)), len - 1);
                if (lower < upper && !_spend(size_t((upper - lower - 1) / -step + 1))) {
                    return;
                }
                for (int64_t i = upper; lower < i; i += step) {
                    _lists.push_back(JpNode{v[size_t(i)], _child_path(paths, path, size_t(i))});
                }
            }
        }

        auto JsonPathRun::_push() -> JpValue& {
            if (_sp == _stack.size()) {
                _stack.emplace_back();
            }
            return _stack[_sp++];
        }

        void JsonPathRun::_code() {
            CodeFrame& f = _codes.back();   // a query frame is pushed over it, never a code frame
            if (f.waiting != JpOp::literal) {
                // a query of the expression has ended: its nodes are
                // _lists[_result, end), dropped once read
                const JpOp op = f.waiting;
                f.waiting = JpOp::literal;
                const size_t count = _lists.size() - _result;
                if (op == JpOp::test) {
                    _push_logical(count != 0);
                } else if (op == JpOp::count) {
                    _push_value(json(int64_t(count)));
                } else if (count == 1) {
                    _push_value(_lists[_result].value);
                } else {
                    _push_nothing();
                }
                _lists.resize(_result);
            }
            const JpCode* code = _d.code.data();
            while (f.pc < f.end) {
                const JpCode& x = code[f.pc++];
                switch (x.op) {
                    case JpOp::literal:
                        _push_value(_d.literals[x.arg]);
                        break;
                    case JpOp::value:
                    case JpOp::test:
                    case JpOp::count: {
                        const JpQuery& q = _d.queries[x.arg];
                        f.waiting = x.op;
                        json start = q.relative ? _current() : _root;
                        _call_query(q, std::move(start), std::string(), false);
                        return;
                    }
                    case JpOp::length: {
                        JpValue& v = _stack[_sp - 1];
                        if (!v.present) {
                            break;
                        }
                        if (v.value.is_string()) {
                            if (!_spend_text(v.value.as_string().size())) {
                                return;   // the run stops (_run)
                            }
                            // in code points
                            int64_t n = 0;
                            for (char c : v.value.as_string().as_string_view()) {
                                n += (uint8_t(c) & 0xC0) != 0x80;
                            }
                            v.value = json(n);
                        } else if (v.value.is_array() || v.value.is_object()) {
                            v.value = json(int64_t(v.value.size()));
                        } else {
                            v.present = false;
                        }
                        break;
                    }
                    case JpOp::compare: {
                        const bool r = _compare(x.compare, _stack[_sp - 2], _stack[_sp - 1]);
                        if (_over) {
                            return;   // the comparison's work passed the bound
                        }
                        --_sp;
                        _stack[_sp - 1].logical = r;
                        break;
                    }
                    case JpOp::not_:
                        _stack[_sp - 1].logical = !_stack[_sp - 1].logical;
                        break;
                    case JpOp::or_jump:
                        if (_stack[_sp - 1].logical) {
                            f.pc = f.begin + x.arg;
                        } else {
                            --_sp;
                        }
                        break;
                    case JpOp::and_jump:
                        if (!_stack[_sp - 1].logical) {
                            f.pc = f.begin + x.arg;
                        } else {
                            --_sp;
                        }
                        break;
                    case JpOp::text_jump: {
                        JpValue& v = _stack[_sp - 1];
                        if (!v.present || !v.value.is_string()) {
                            v.logical = false;
                            f.pc = f.begin + x.arg;
                        }
                        break;
                    }
                    case JpOp::match:
                    case JpOp::search: {
                        const JpValue& p = _stack[_sp - 1];
                        JpValue& text = _stack[_sp - 2];
                        bool r = false;
                        if (p.present && p.value.is_string()) {
                            // the pattern compiled once a run (_pattern),
                            // and the run over the text charged by its work
                            const optional<txt::regex> re = _pattern(p.value.as_string());
                            if (_over) {
                                return;
                            }
                            if (re) {
                                const string s = detail::string_or(text.value);
                                if (!_spend_match(s.size(), txt::detail::RegexAccess::work(*re))) {
                                    return;
                                }
                                r = x.op == JpOp::match ? re->full_match(s) : re->contains(s);
                            }
                        }
                        --_sp;
                        text.logical = r;
                        break;
                    }
                    case JpOp::match_re:
                    case JpOp::search_re: {
                        JpValue& text = _stack[_sp - 1];
                        bool r = false;
                        const optional<txt::regex>& re = _d.regexes[x.arg];
                        if (text.present && text.value.is_string() && re) {
                            const string s = text.value.as_string();
                            if (!_spend_match(s.size(), txt::detail::RegexAccess::work(*re))) {   // compiled once, with the query
                                return;
                            }
                            r = x.op == JpOp::match_re ? re->full_match(s) : re->contains(s);
                        }
                        text.logical = r;
                        break;
                    }
                }
            }
            _pop_frame();
        }

        bool JsonPathRun::_spend_numbers(const json& a, const json& b) noexcept {
            const optional<string> ta = a.number_text();
            const optional<string> tb = b.number_text();
            if (!ta && !tb) {
                return !_over;   // numbers held as such: constant work, nothing counted
            }
            return _spend(1 + ((ta ? ta->size() : 0) + (tb ? tb->size() : 0)) / 64);
        }

        optional<txt::regex> JsonPathRun::_pattern(const string& text) {
            const std::string_view t = text.as_string_view();
            for (const Pattern& p : _patterns) {
                const std::string_view k = p.text.as_string_view();
                if (k.size() != t.size()) {
                    continue;
                }
                if (k.data() != t.data()) {   // another string of that size: its bytes compared
                    if (!_spend(t.size() / 64)) {
                        return nullopt;
                    }
                    if (k != t) {
                        continue;
                    }
                }
                return p.re;
            }
            // compiled: the pattern read (translated, parsed), and its
            // program by its memory, a node for every 4 instructions' worth
            // (16 bytes each: 64 bytes a node, as a node held elsewhere; its
            // classes by their bytes, fix-regex-class-memory), so that the
            // programs a run makes and drops stay within its bound in memory
            // too ((x{100}){150}: 240 KB, 3 751 nodes) and the compiler's
            // steps (the classes sealed among them), a node for every 64
            // (B9: turns that write nothing, (((){46}){46}){46}, 0.3 ms for
            // a program of 3); the compile stops where the bound would: no
            // more steps or instructions than what is left of it buys
            if (!_spend_text(t.size())) {
                return nullopt;
            }
            const size_t left = _max - _used;   // _used <= _max: not over
            const size_t unit_cap = left < (~size_t(0)) / 4 ? left * 4 : ~size_t(0);
            const size_t step_cap = left < (~size_t(0)) / 64 ? left * 64 : ~size_t(0);
            txt::detail::RegexCost cost;
            optional<txt::regex> re = iregexp_compile(t, unit_cap, step_cap, cost);
            if (cost.over) {
                _over = true;   // stopped at what the bound buys, the program before any of it was written
                return nullopt;
            }
            if (!_spend(cost.steps / 64 + (re ? cost.units / 4 : 0))) {
                return nullopt;
            }
            if (_patterns.size() < MaxPatterns) {
                _patterns.push_back(Pattern{text, re});
            }
            return re;
        }

        bool JsonPathRun::_less(const json& a, const json& b) noexcept {
            if (a.is_number() && b.is_number()) {
                if (!_spend_numbers(a, b)) {   // a number kept as its text is read again
                    return false;
                }
                auto ai = encoding::detail::number_int(a), bi = encoding::detail::number_int(b);
                if (ai && bi) {
                    return *ai < *bi;
                }
                return a.as_double(0) < b.as_double(0);
            }
            if (a.is_string() && b.is_string()) {
                const std::string_view x = a.as_string().as_string_view(), y = b.as_string().as_string_view();
                if (!_spend_text(std::min(x.size(), y.size()))) {
                    return false;
                }
                // by code points: UTF-8's bytes sort as the code points
                return x < y;
            }
            return false;
        }

        bool JsonPathRun::_equal(const JpValue& a, const JpValue& b) noexcept {
            if (!a.present || !b.present) {
                return !a.present && !b.present;
            }
            const json& x = a.value;
            const json& y = b.value;
            const bool texts = x.is_string() && y.is_string();
            if (x.is_number() && y.is_number()) {
                if (!_spend_numbers(x, y)) {   // a number kept as its text is read again
                    return false;
                }
                return x == y;
            }
            if (!texts && !((x.is_array() && y.is_array()) || (x.is_object() && y.is_object()))) {
                return x == y;   // booleans, null, or kinds apart: constant work
            }
            // the work the comparison may do: what is left of the bound
            size_t left = _used < _max ? _max - _used : 0;
            const size_t had = left;
            const optional<bool> r = JsonAccess::equal_within(x, y, left);
            _used += had - left;
            if (!r) {
                _over = true;
                return false;
            }
            return *r;
        }

        bool JsonPathRun::_compare(JpCompare op, const JpValue& a, const JpValue& b) noexcept {
            const bool both = a.present && b.present;
            switch (op) {
                case JpCompare::eq: return _equal(a, b);
                case JpCompare::ne: return !_equal(a, b);
                case JpCompare::lt: return both && _less(a.value, b.value);
                case JpCompare::gt: return both && _less(b.value, a.value);
                case JpCompare::le: return (both && _less(a.value, b.value)) || _equal(a, b);
                case JpCompare::ge: return (both && _less(b.value, a.value)) || _equal(a, b);
            }
            return false;
        }
    }

    json_path::json_path(const string& query)
    : json_path(parse(query).value()) {
    }

    expected<json_path, json_path::error> json_path::parse(const string& query) noexcept {
        tracked_ptr<detail::JsonPathData> d = make_tracked<detail::JsonPathData>();
        d->text = query;
        detail::JsonPathParser p(query.as_string_view(), *d);
        error failed;
        if (!p.parse(failed)) {
            return unexpected<error>(std::move(failed));
        }
        json_path q;
        q._data = d;
        return q;
    }

    vector<json> json_path::select(const json& value) const noexcept {
        detail::JsonPathRun run(*_data, value, false);
        vector<detail::JpNode> nodes;
        run.query(_data->top, value, std::string(), nodes);
        vector<json> out;
        out.reserve(nodes.size());
        for (auto& n : nodes) {
            out.push_back(std::move(n.value));
        }
        return out;
    }

    vector<json_path::node> json_path::nodes(const json& value) const noexcept {
        detail::JsonPathRun run(*_data, value, true);
        vector<detail::JpNode> nodes;
        run.query(_data->top, value, std::string("$"), nodes);
        vector<node> out;
        out.reserve(nodes.size());
        for (auto& n : nodes) {
            out.push_back(node{string(n.path), std::move(n.value)});
        }
        return out;
    }

    expected<vector<json>, json_path::error> json_path::select(const json& value, const options& o) const noexcept {
        detail::JsonPathRun run(*_data, value, false, o.max_nodes);
        vector<detail::JpNode> nodes;
        run.query(_data->top, value, std::string(), nodes);
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        vector<json> out;
        out.reserve(nodes.size());
        for (auto& n : nodes) {
            out.push_back(std::move(n.value));
        }
        return out;
    }

    expected<vector<json_path::node>, json_path::error> json_path::nodes(const json& value, const options& o) const noexcept {
        detail::JsonPathRun run(*_data, value, true, o.max_nodes);
        vector<detail::JpNode> nodes;
        run.query(_data->top, value, std::string("$"), nodes);
        if (run.over()) {
            return unexpected<error>(_too_many(o));
        }
        vector<node> out;
        out.reserve(nodes.size());
        for (auto& n : nodes) {
            out.push_back(node{string(n.path), std::move(n.value)});
        }
        return out;
    }

    bool json_path::singular() const noexcept {
        return _data->singular(_data->top);
    }

    expected<vector<json>, json::error> json::query(const string& path) const noexcept {
        auto q = json_path::parse(path);
        if (!q) {
            return unexpected<error>(std::move(q.error()));
        }
        return q->select(*this);
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        bool JsonPathParser::_fail(error& failed, size_t at, const char* words) {
            failed = error(errc::syntax, at, string(words));
            return false;
        }

        void JsonPathParser::_space() noexcept {
            while (_i < _q.size() && _blank(_q[_i])) {
                ++_i;
            }
        }

        void JsonPathParser::GroupFrame::set_at(size_t at) noexcept {
            at_lo = uint32_t(at);
            at_hi = uint16_t(at >> 32);
        }

        void JsonPathParser::_name(JpSelector& sel, std::string_view name) {
            sel.name_at = uint32_t(_d.names.size());
            sel.name_size = uint32_t(name.size());
            _d.names.insert(_d.names.end(), name.begin(), name.end());
        }

        void jp_path_index(std::string& p, size_t i) {
            p += '[';
            p += std::to_string(i);
            p += ']';
        }

        void JsonPathRun::_call_code(uint32_t fragment) {
            const JpFragment& x = _d.fragments[fragment];
            _kinds.push_back(Kind::code);
            _codes.push_back(CodeFrame{x.begin, x.begin, x.end, JpOp::literal});
        }

        void JsonPathRun::_select_plain(const JpSegment& s, const json& v, const std::string& path, bool paths) {
            for (const JpSelector& sel : _d.selectors_of(s)) {
                _select_one(sel, v, path, paths);
                if (_over) {   // no selector after the bound
                    return;
                }
            }
        }

        auto JsonPathRun::_current() const noexcept -> json {
            const QueryFrame& f = _queries.back();
            const json& v = _subject_value(f);
            return JsonAccess::child(v, f.element);
        }

        void JsonPathRun::_push_value(const json& v) {
            JpValue& x = _push();
            x.present = true;
            x.value = v;
        }
    }

    json_path::json_path() noexcept
    : _data([] {
          tracked_ptr<detail::JsonPathData> d = make_tracked<detail::JsonPathData>();
          d->text = string("$");
          return d;
      }()) {
    }

    json_path::error json_path::_too_many(const options& o) noexcept {
        error e(errc::limit_exceeded, 0, string("the query selected more than " + std::to_string(o.max_nodes) + " nodes"));
        detail::ErrorAccess::without_place(e);
        return e;
    }
}
