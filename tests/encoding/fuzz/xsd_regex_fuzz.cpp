//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML Schema's regular expressions (Part 2, Appendix F) translated to
// txt::regex (src/encoding/detail/xsd_regex.h). The first byte chooses:
// - odd: the rest is a pattern of any bytes: translated or refused, and a
//   translation compiles or is refused by txt::regex's ceilings, nothing
//   else;
// - even: a pattern made of the input's bytes over a small alphabet of
//   tokens (characters, '.', classes with ranges, negation and
//   subtraction, \d \s \w, escapes, groups, alternation, every quantifier)
//   and texts over a small alphabet: a pattern the reference matcher here
//   reads (written for this harness from Appendix F's grammar, a
//   backtracking matcher on sets of positions) is translated, and its
//   full matches of every text are the reference's.
//
//   tests/fuzz/run.sh tests/encoding/fuzz/xsd_regex_fuzz.cpp 300
#include <sgcl/txt/regex.h>
#include <src/encoding/detail/xsd_regex.h>   // the library's, DESIGN 571
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {
    // ---- the reference: Appendix F's grammar over the texts' alphabet

    // The texts' characters: what every class is asked about
    const char Alphabet[] = {'a', 'b', 'c', '-', '^', '1', ' ', '.', '\n'};

    using Class = std::function<bool(char)>;

    struct Node {
        enum Kind { chr, cls, alt, seq, rep } kind;
        char c = 0;
        Class pred;
        std::vector<std::unique_ptr<Node>> kids;
        int min = 1, max = 1;   // rep: max -1 unbounded
    };

    class Parser {
    public:
        explicit Parser(const std::string& p)
        : _p(p) {
        }

        std::unique_ptr<Node> parse() {
            auto n = _regexp();
            if (!n || _i != _p.size()) return nullptr;
            return n;
        }

    private:
        const std::string& _p;
        size_t _i = 0;
        int _depth = 0;

        bool _at(char c) const {
            return _i < _p.size() && _p[_i] == c;
        }

        std::unique_ptr<Node> _regexp() {
            if (++_depth > 40) return nullptr;
            auto a = std::make_unique<Node>();
            a->kind = Node::alt;
            while (true) {
                auto b = _branch();
                if (!b) return nullptr;
                a->kids.push_back(std::move(b));
                if (!_at('|')) break;
                ++_i;
            }
            --_depth;
            return a;
        }

        std::unique_ptr<Node> _branch() {
            auto s = std::make_unique<Node>();
            s->kind = Node::seq;
            while (_i < _p.size() && !_at('|') && !_at(')')) {
                auto atom = _atom();
                if (!atom) return nullptr;
                s->kids.push_back(_quantified(std::move(atom)));
                if (!s->kids.back()) return nullptr;
            }
            return s;
        }

        std::unique_ptr<Node> _quantified(std::unique_ptr<Node> atom) {
            if (_i >= _p.size()) return atom;
            int min, max;
            char q = _p[_i];
            if (q == '?') {
                min = 0, max = 1;
            } else if (q == '*') {
                min = 0, max = -1;
            } else if (q == '+') {
                min = 1, max = -1;
            } else if (q == '{') {
                size_t close = _p.find('}', _i);
                if (close == std::string::npos) return nullptr;
                std::string body = _p.substr(_i + 1, close - _i - 1);
                size_t comma = body.find(',');
                auto num = [](const std::string& s, int& out) {
                    if (s.empty() || s.size() > 2) return false;
                    out = 0;
                    for (char c : s) {
                        if (c < '0' || c > '9') return false;
                        out = out * 10 + (c - '0');
                    }
                    return true;
                };
                if (comma == std::string::npos) {
                    if (!num(body, min)) return nullptr;
                    max = min;
                } else {
                    if (!num(body.substr(0, comma), min)) return nullptr;
                    std::string rest = body.substr(comma + 1);
                    if (rest.empty()) {
                        max = -1;
                    } else if (!num(rest, max) || max < min) {
                        return nullptr;
                    }
                }
                _i = close;
            } else {
                return atom;
            }
            ++_i;
            auto r = std::make_unique<Node>();
            r->kind = Node::rep;
            r->min = min;
            r->max = max;
            r->kids.push_back(std::move(atom));
            return r;
        }

        // \d \s \w on the alphabet (\w: not punctuation, separators, others;
        // '^' is a symbol, '-' and '.' punctuation)
        static std::optional<Class> _multi(char e) {
            switch (e) {
                case 'd': return Class([](char c) { return c >= '0' && c <= '9'; });
                case 'D': return Class([](char c) { return !(c >= '0' && c <= '9'); });
                case 's': return Class([](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; });
                case 'S': return Class([](char c) { return !(c == ' ' || c == '\t' || c == '\n' || c == '\r'); });
                case 'w': return Class([](char c) { return std::isalnum(uint8_t(c)) || c == '^'; });
                case 'W': return Class([](char c) { return !(std::isalnum(uint8_t(c)) || c == '^'); });
                default: return std::nullopt;
            }
        }

        static std::optional<char> _single(char e) {
            switch (e) {
                case 'n': return '\n';
                case 'r': return '\r';
                case 't': return '\t';
                case '\\': case '|': case '.': case '?': case '*': case '+': case '(': case ')': case '{': case '}': case '-': case '[': case ']': case '^':
                    return e;
                default: return std::nullopt;
            }
        }

        std::unique_ptr<Node> _atom() {
            char c = _p[_i];
            if (c == '(') {
                ++_i;
                auto r = _regexp();
                if (!r || !_at(')')) return nullptr;
                ++_i;
                return r;
            }
            if (c == '.') {
                ++_i;
                auto n = std::make_unique<Node>();
                n->kind = Node::cls;
                n->pred = [](char x) { return x != '\n' && x != '\r'; };
                return n;
            }
            if (c == '[') {
                auto cls = _class();
                if (!cls) return nullptr;
                auto n = std::make_unique<Node>();
                n->kind = Node::cls;
                n->pred = *cls;
                return n;
            }
            if (c == '\\') {
                if (_i + 1 >= _p.size()) return nullptr;
                char e = _p[_i + 1];
                _i += 2;
                auto n = std::make_unique<Node>();
                if (auto m = _multi(e)) {
                    n->kind = Node::cls;
                    n->pred = *m;
                    return n;
                }
                auto s = _single(e);
                if (!s) return nullptr;
                n->kind = Node::chr;
                n->c = *s;
                return n;
            }
            // Char: none of . \ ? * + ( ) | [ ]; '{' and '}' read here as
            // nothing (the generator writes them only in quantifiers)
            if (c == '?' || c == '*' || c == '+' || c == ')' || c == '|' || c == ']' || c == '{' || c == '}') return nullptr;
            ++_i;
            auto n = std::make_unique<Node>();
            n->kind = Node::chr;
            n->c = c;
            return n;
        }

        // charClassExpr: '[' ('^')? (range | escape)+ ('-' charClassExpr)? ']'
        std::optional<Class> _class() {
            if (++_depth > 40) return std::nullopt;
            ++_i;   // '['
            bool negated = false;
            if (_at('^')) {
                negated = true;
                ++_i;
            }
            std::vector<Class> parts;
            std::optional<Class> minus;
            bool first = true;
            while (true) {
                if (_i >= _p.size()) return std::nullopt;
                char c = _p[_i];
                if (c == ']') {
                    if (first) return std::nullopt;
                    ++_i;
                    break;
                }
                if (c == '-' && _i + 1 < _p.size() && _p[_i + 1] == '[') {
                    if (first) return std::nullopt;
                    ++_i;
                    minus = _class();
                    if (!minus || !_at(']')) return std::nullopt;
                    ++_i;
                    break;
                }
                if (c == '[') return std::nullopt;
                // one character (or escape) and maybe a range
                std::optional<char> lo;
                if (c == '\\') {
                    if (_i + 1 >= _p.size()) return std::nullopt;
                    char e = _p[_i + 1];
                    if (auto m = _multi(e)) {
                        parts.push_back(*m);
                        _i += 2;
                        first = false;
                        continue;
                    }
                    lo = _single(e);
                    if (!lo) return std::nullopt;
                    _i += 2;
                } else if (c == '-') {
                    // a '-' only first or last in its group
                    bool last = _i + 1 < _p.size() && _p[_i + 1] == ']';
                    if (!first && !last) return std::nullopt;
                    lo = '-';
                    ++_i;
                    parts.push_back([](char x) { return x == '-'; });
                    first = false;
                    continue;
                } else {
                    lo = c;
                    ++_i;
                }
                if (_at('-') && _i + 1 < _p.size() && _p[_i + 1] != ']' && _p[_i + 1] != '[') {
                    ++_i;
                    char h = _p[_i];
                    std::optional<char> hi;
                    if (h == '\\') {
                        if (_i + 1 >= _p.size()) return std::nullopt;
                        hi = _single(_p[_i + 1]);
                        if (!hi) return std::nullopt;
                        _i += 2;
                    } else {
                        if (h == '[' || h == '-') return std::nullopt;
                        hi = h;
                        ++_i;
                    }
                    if (uint8_t(*hi) < uint8_t(*lo)) return std::nullopt;
                    char a = *lo, b = *hi;
                    parts.push_back([a, b](char x) { return uint8_t(x) >= uint8_t(a) && uint8_t(x) <= uint8_t(b); });
                } else {
                    char a = *lo;
                    parts.push_back([a](char x) { return x == a; });
                }
                first = false;
            }
            --_depth;
            Class base = [parts, negated](char x) {
                bool in = false;
                for (auto& p : parts) in = in || p(x);
                return negated ? !in : in;
            };
            if (!minus) return base;
            Class m = *minus;
            return Class([base, m](char x) { return base(x) && !m(x); });
        }
    };

    // The end positions a node reaches from `at`
    std::set<size_t> ends(const Node& n, const std::string& t, size_t at, int budget = 0) {
        std::set<size_t> out;
        switch (n.kind) {
            case Node::chr:
                if (at < t.size() && t[at] == n.c) out.insert(at + 1);
                break;
            case Node::cls:
                if (at < t.size() && n.pred(t[at])) out.insert(at + 1);
                break;
            case Node::alt:
                for (auto& k : n.kids) {
                    auto e = ends(*k, t, at);
                    out.insert(e.begin(), e.end());
                }
                break;
            case Node::seq: {
                std::set<size_t> cur{at};
                for (auto& k : n.kids) {
                    std::set<size_t> next;
                    for (size_t p : cur) {
                        auto e = ends(*k, t, p);
                        next.insert(e.begin(), e.end());
                    }
                    cur.swap(next);
                }
                out = cur;
                break;
            }
            case Node::rep: {
                std::set<size_t> cur{at};
                int limit = n.max < 0 ? int(t.size()) + n.min + 1 : n.max;
                for (int i = 0; i <= limit; ++i) {
                    if (i >= n.min) out.insert(cur.begin(), cur.end());
                    if (i == limit) break;
                    std::set<size_t> next;
                    for (size_t p : cur) {
                        auto e = ends(*n.kids[0], t, p);
                        next.insert(e.begin(), e.end());
                    }
                    if (next.empty()) break;
                    cur.swap(next);
                }
                break;
            }
        }
        (void)budget;
        return out;
    }

    const char* const Tokens[] = {"a", "b", "c", "-", "^", ".", "|", "(", ")", "?", "*", "+", "{1}", "{0,2}", "{2,}", "{0}", "[", "]", "[^", "-[", "a-c", "\\d", "\\s",
                                  "\\w", "\\D", "\\W", "\\-", "\\.", "\\^", "\\|", "1", " ", "\\n", "[a-b]", "[^a]", "(a|b)", "[a-c-[b]]"};
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    if (data[0] & 1) {
        const sgcl_fuzz::exact pattern(data + 1, size - 1);
        std::string out, error;
        if (sgcl::encoding::detail::xsd_regex_translate(pattern.view(), out, error)) {
            sgcl::txt::detail::RegexCost cost;
            (void)sgcl::txt::detail::RegexAccess::compile(sgcl::string(out), size_t(1) << 20, size_t(1) << 22, cost);
        }
        return 0;
    }
    // the pattern: tokens until a byte 0xFF; then texts split by 0xFE
    size_t i = 1;
    std::string pattern;
    size_t tokens = 0;
    for (; i < size && data[i] != 0xFF && tokens < 24; ++i, ++tokens) {
        pattern += Tokens[data[i] % (sizeof(Tokens) / sizeof(Tokens[0]))];
    }
    Parser p(pattern);
    auto ref = p.parse();
    if (!ref) {
        return 0;
    }
    std::string out, error;
    if (!sgcl::encoding::detail::xsd_regex_translate(pattern, out, error)) {
        __builtin_trap();   // a pattern of the grammar refused
    }
    auto re = sgcl::txt::regex::compile(sgcl::string(out));
    if (!re) {
        __builtin_trap();
    }
    std::vector<std::string> texts{std::string()};
    for (++i; i < size && texts.size() < 16; ++i) {
        if (data[i] == 0xFE) {
            texts.emplace_back();
        } else if (texts.back().size() < 12) {
            texts.back() += Alphabet[data[i] % sizeof(Alphabet)];
        }
    }
    for (auto& t : texts) {
        bool expected = ends(*ref, t, 0).count(t.size()) > 0;
        if (re->full_match(sgcl::string(t)) != expected) {
            __builtin_trap();
        }
    }
    return 0;
}
