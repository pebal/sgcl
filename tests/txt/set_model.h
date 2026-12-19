//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The sets of txt::transliterator::from_rules (UTS #35 Part 2, 10.3.3) and a
// plain model of them (DESIGN 1310), for the tests (tests/txt/
// transliterate_sets.cpp) and the fuzzing (tests/txt/fuzz/
// transform_rules_fuzz.cpp): a generator writes rules of variables and one
// set, of code points, ranges, strings, properties, nested sets, the
// complement and the operators & and -, from a source of choices; the model
// builds the same set member by member (a std::set of code points and one of
// strings, the operators applied left to right as the rules' reader does)
// and answers what the rule "[[set] & [domain]] > X;" makes of a text: at
// each place the set's strings, the longest first, then its code point.
// Everything is held within a small domain of code points and strings, so a
// complement is taken within it (the final & keeps the rest out); the
// probe text holds every member of the domain apart, and pairs of them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace set_model {
    // the order of a set's strings as the reader keeps them: the longer
    // first, then by code point
    struct StringOrder {
        bool operator()(const std::u32string& a, const std::u32string& b) const {
            return a.size() != b.size() ? a.size() > b.size() : a < b;
        }
    };

    struct Set {
        std::set<char32_t> cps;
        std::set<std::u32string, StringOrder> strings;
    };

    // the domain: code points (one of them outside every letter property),
    // and strings of them
    inline const std::vector<char32_t>& domain_cps() {
        static const std::vector<char32_t> d = {U'a', U'b', U'c', U'd', U'e', U'A', U'B', U'é', U'\U0001F600', U'-', U'0'};
        return d;
    }

    inline const std::vector<std::u32string>& domain_strings() {
        static const std::vector<std::u32string> d = {U"ab", U"abc", U"ba", U"cd", U"\U0001F600a", U"bcd"};
        return d;
    }

    inline bool letter(char32_t c) {
        return (c >= U'a' && c <= U'e') || c == U'A' || c == U'B' || c == U'é';
    }

    inline std::string utf8(char32_t c) {
        std::string out;
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
        return out;
    }

    inline std::string utf8(const std::u32string& s) {
        std::string out;
        for (char32_t c : s) {
            out += utf8(c);
        }
        return out;
    }

    // a code point as the rules write it in a set
    inline std::string spelled(char32_t c) {
        if (c == U'é') {
            return "\\u00E9";
        }
        if (c == U'\U0001F600') {
            return "\\x{1F600}";
        }
        if (c == U'-') {
            return "\\-";
        }
        return std::string(1, char(c));
    }

    inline std::string spelled(const std::u32string& s) {
        std::string out = "{";
        for (char32_t c : s) {
            out += spelled(c);
        }
        return out + "}";
    }

    // The generator: `pick(n)` a choice in [0, n). char_operands: a single
    // code point or a string may stand beside an operator, after it or
    // (but for a code point: a - after it makes a range) before it; the
    // reader takes it, ICU 78 refuses it (U_MALFORMED_SET), so the tests
    // against ICU leave it out: there each operand is a set
    template<class Pick>
    struct Generator {
        Pick pick;
        bool char_operands = true;
        std::vector<Set> vars;   // the variables defined so far
        size_t uses = 0, ands = 0, minuses = 0, complements = 0, strings = 0, properties = 0, variables = 0;

        Set all() const {
            Set s;
            s.cps.insert(domain_cps().begin(), domain_cps().end());
            s.strings.insert(domain_strings().begin(), domain_strings().end());
            return s;
        }

        static void unite(Set& a, const Set& b) {
            a.cps.insert(b.cps.begin(), b.cps.end());
            a.strings.insert(b.strings.begin(), b.strings.end());
        }

        static void cut(Set& a, const Set& b) {
            Set out;
            for (char32_t c : a.cps) {
                if (b.cps.count(c)) {
                    out.cps.insert(c);
                }
            }
            for (const auto& s : a.strings) {
                if (b.strings.count(s)) {
                    out.strings.insert(s);
                }
            }
            a = out;
        }

        static void minus(Set& a, const Set& b) {
            for (char32_t c : b.cps) {
                a.cps.erase(c);
            }
            for (const auto& s : b.strings) {
                a.strings.erase(s);
            }
        }

        // the complement within the domain: the strings go (UTS #35's
        // reader and this library's: a complement holds no strings)
        Set complement(const Set& a) const {
            Set out;
            for (char32_t c : domain_cps()) {
                if (!a.cps.count(c)) {
                    out.cps.insert(c);
                }
            }
            return out;
        }

        // a property's set within the domain
        Set property(std::string& text) {
            ++properties;
            Set s;
            switch (pick(6)) {
                case 0:
                    text = "[:Lu:]";
                    s.cps = {U'A', U'B'};
                    return s;
                case 1:
                    text = "[:^Lu:]";
                    for (char32_t c : domain_cps()) {
                        if (c != U'A' && c != U'B') {
                            s.cps.insert(c);
                        }
                    }
                    return s;
                case 2:
                    text = "\\p{Ll}";
                    s.cps = {U'a', U'b', U'c', U'd', U'e', U'é'};
                    return s;
                case 3:
                    text = "\\P{L}";
                    for (char32_t c : domain_cps()) {
                        if (!letter(c)) {
                            s.cps.insert(c);
                        }
                    }
                    return s;
                case 4:
                    text = "[:L:]";
                    for (char32_t c : domain_cps()) {
                        if (letter(c)) {
                            s.cps.insert(c);
                        }
                    }
                    return s;
                default:
                    text = "[:ASCII:]";
                    for (char32_t c : domain_cps()) {
                        if (c < 0x80) {
                            s.cps.insert(c);
                        }
                    }
                    return s;
            }
        }

        // a member that is a set ([…], a property, a variable): may stand
        // after an operator, and an operator may follow it
        Set set_member(std::string& text, int depth) {
            const int n = depth >= 4 ? 2 : 3;
            const int k = vars.empty() ? pick(n) : pick(n + 1);
            if (k == 0) {
                return property(text);
            }
            if (k == 1 && depth < 4) {
                return set(text, depth + 1);
            }
            if (k == n && !vars.empty()) {
                ++variables;
                const size_t v = pick(int(vars.size()));
                text = "$v" + std::to_string(v);
                return vars[v];
            }
            return property(text);
        }

        // [ … ]: members, each joined to what is before it by the union, & or -
        Set set(std::string& text, int depth) {
            const bool negate = pick(5) == 0;
            text = negate ? "[^" : "[";
            Set acc;
            bool after_char = false;   // a single code point before: a - would make a range
            bool after_set = false;    // a set before ([…], a property, a variable)
            for (int k = 0, members = pick(6); k < members; ++k) {
                int op = 0;   // 0 union, 1 &, 2 -
                if (k > 0 && !after_char && (char_operands || after_set) && pick(3) == 0) {
                    op = 1 + pick(2);
                }
                if (op) {
                    text += op == 1 ? " & " : " - ";
                    (op == 1 ? ands : minuses) += 1;
                } else if (k > 0) {
                    text += " ";
                }
                std::string t;
                Set m;
                after_char = false;
                const int kind = op && !char_operands ? 3 : pick(5);
                after_set = false;
                if (kind == 0) {
                    const char32_t c = domain_cps()[pick(int(domain_cps().size()))];
                    t = spelled(c);
                    m.cps.insert(c);
                    after_char = op == 0;
                } else if (kind == 1 && !op) {
                    // a range of one code point, a-a, only where char_operands
                    // (ICU 78 refuses it, U_MALFORMED_SET; the reader takes it as the code point)
                    static const char32_t ends[][2] = {{U'a', U'c'}, {U'b', U'e'}, {U'A', U'B'}, {U'a', U'a'}};
                    const auto& r = ends[pick(char_operands ? 4 : 3)];
                    t = std::string(1, char(r[0])) + "-" + std::string(1, char(r[1]));
                    for (char32_t c : domain_cps()) {
                        if (c >= r[0] && c <= r[1]) {
                            m.cps.insert(c);
                        }
                    }
                } else if (kind == 2) {
                    ++strings;
                    const std::u32string& s = domain_strings()[pick(int(domain_strings().size()))];
                    t = spelled(s);
                    m.strings.insert(s);
                } else {
                    m = set_member(t, depth);
                    after_set = true;
                }
                text += t;
                if (op == 1) {
                    cut(acc, m);
                } else if (op == 2) {
                    minus(acc, m);
                } else {
                    unite(acc, m);
                }
            }
            text += "]";
            if (negate) {
                ++complements;
                return complement(acc);
            }
            return acc;
        }

        // rules of up to three variables and one rule of a set; the set the
        // rule matches, within the domain
        std::string rules(Set& made) {
            ++uses;
            vars.clear();
            std::string out;
            for (int v = 0, n = pick(4); v < n; ++v) {
                std::string t;
                Set s = set(t, 1);
                out += "$v" + std::to_string(v) + " = " + t + ";\n";
                vars.push_back(s);
            }
            std::string t;
            made = set(t, 0);
            cut(made, all());
            std::string dom = "[";
            for (char32_t c : domain_cps()) {
                dom += spelled(c);
            }
            for (const auto& s : domain_strings()) {
                dom += spelled(s);
            }
            out += "[" + t + " & " + dom + "]] > X;\n";
            return out;
        }
    };

    // the probe: every member of the domain apart, and some side by side
    inline std::u32string probe() {
        std::u32string p;
        for (char32_t c : domain_cps()) {
            p += c;
            p += U' ';
        }
        for (const auto& s : domain_strings()) {
            p += s;
            p += U' ';
        }
        p += U"abcd babc \U0001F600ab cdab-0 ";
        return p;
    }

    // what "[set] > X;" makes of the text: at each place the set's strings
    // in their order, then its code point
    inline std::u32string transform(const Set& s, const std::u32string& text) {
        std::u32string out;
        for (size_t i = 0; i < text.size();) {
            bool done = false;
            for (const auto& str : s.strings) {
                if (!str.empty() && text.compare(i, str.size(), str) == 0) {
                    out += U'X';
                    i += str.size();
                    done = true;
                    break;
                }
            }
            if (done) {
                continue;
            }
            out += s.cps.count(text[i]) ? U'X' : text[i];
            ++i;
        }
        return out;
    }
}
