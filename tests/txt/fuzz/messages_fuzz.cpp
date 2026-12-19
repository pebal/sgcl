//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The message catalogs and MessageFormat on any input. The first byte picks
// the path (and a locale of a short list); the rest is the input. What must
// hold:
//   - catalog::parse_po of any text refuses it or reads a catalog whose .mo
//     (to_mo) reads back to the same answers for every message it holds, and
//     writes the same bytes again;
//   - catalog::parse_mo of any bytes refuses them or reads a catalog that
//     goes through to_mo and back to the same answers;
//   - a Plural-Forms of any text gives every n a form below nplurals, and is
//     read by PluralParser's loop as the descent of calls it replaced reads
//     it (package 1212): the same nodes in the same order and root, or the
//     same refusal at the same token;
//   - message_format::parse of any text refuses it or reads a message that
//     writes, with any arguments, valid UTF-8 from valid UTF-8, never
//     throwing.
// Every reading is of libFuzzer's own buffer or of a malloc'd copy of exactly
// its size (detail entries the public calls wrap), never of a copy on the
// managed heap, where ASan does not see a read past the end.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/messages_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/time.h>
#include <sgcl/time/message_dates.h>
#include <sgcl/txt/txt.h>
#include <src/txt/catalog_state.h>   // a catalog's messages (the library's, DESIGN 571)
#include <src/txt/detail/catalog.h>    // PluralParser, against the descent below
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const char* const Locales[] = {"en", "pl", "ar", "ru", "ja", "de-CH", "cy", "hi"};
    const uint64_t Ns[] = {0, 1, 2, 3, 5, 11, 21, 101, 1000000, 18446744073709551615ull};

    // every message of a and b answers alike
    void same_answers(const txt::catalog& a, const txt::catalog& b) {
        const auto* d = txt::detail::CatalogReader::data(a);
        check(a.size() == b.size());
        if (!d) {
            return;
        }
        for (size_t i = 0; i < d->ids.size(); ++i) {
            const string& id = d->ids[i];
            const string& plural = d->plurals[i];
            if (d->has_context[i]) {
                const string& ctx = d->contexts[i];
                check(a.translate(id, ctx) == b.translate(id, ctx));
                for (uint64_t n : Ns) {
                    check(a.translate(id, plural, n, ctx) == b.translate(id, plural, n, ctx));
                }
            } else {
                check(a.translate(id) == b.translate(id));
                for (uint64_t n : Ns) {
                    check(a.translate(id, plural, n) == b.translate(id, plural, n));
                }
            }
        }
        for (uint64_t n : Ns) {
            check(a.plural_index(n) == b.plural_index(n));
        }
    }

    void po_path(std::string_view in) {
        auto c = txt::detail::parse_po_text(in);
        if (!c) {
            check(!c.error().message().empty());
            return;
        }
        auto mo = c->to_mo();
        auto back = txt::catalog::parse_mo(span<const byte>(mo.data(), mo.size()));
        check(back.has_value());
        same_answers(*c, *back);
        auto again = back->to_mo();
        check(again.size() == mo.size());
        for (size_t i = 0; i < mo.size(); ++i) {
            check(again[i] == mo[i]);
        }
    }

    void mo_path(std::string_view in) {
        auto c = txt::catalog::parse_mo(span<const byte>(reinterpret_cast<const byte*>(in.data()), in.size()));
        if (!c) {
            return;
        }
        auto mo = c->to_mo();
        auto back = txt::catalog::parse_mo(span<const byte>(mo.data(), mo.size()));
        check(back.has_value());
        same_answers(*c, *back);
    }

    // The plural rule's parser as it was before package 1212: a descent of
    // calls a level (_ternary, _binary by level, _unary), MaxDepth 200
    // counted at each call; its tokens as PluralParser::_next reads them
    struct DescentParser {
        enum Tok : uint8_t {
            TEnd, TBad, TNum, TVar, TNot, TMul, TDiv, TMod, TAdd, TSub, TLt, TGt, TLe, TGe, TEq, TNe,
            TAnd, TOr, TQuest, TColon, TOpen, TClose,
        };
        std::string_view s;
        size_t i = 0, at = 0;
        Tok tok = TEnd;
        uint64_t num = 0;
        std::vector<txt::detail::PluralNode> nodes;

        void next() {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) {
                ++i;
            }
            at = i;
            if (i >= s.size()) {
                tok = TEnd;
                return;
            }
            char c = s[i++];
            char d = i < s.size() ? s[i] : '\0';
            switch (c) {
                case '\0': case ';': case '\n': --i; tok = TEnd; return;
                case 'n': tok = TVar; return;
                case '*': tok = TMul; return;
                case '/': tok = TDiv; return;
                case '%': tok = TMod; return;
                case '+': tok = TAdd; return;
                case '-': tok = TSub; return;
                case '?': tok = TQuest; return;
                case ':': tok = TColon; return;
                case '(': tok = TOpen; return;
                case ')': tok = TClose; return;
                case '!': if (d == '=') { ++i; tok = TNe; } else { tok = TNot; } return;
                case '=': tok = d == '=' ? (++i, TEq) : TBad; return;
                case '<': tok = d == '=' ? (++i, TLe) : TLt; return;
                case '>': tok = d == '=' ? (++i, TGe) : TGt; return;
                case '&': tok = d == '&' ? (++i, TAnd) : TBad; return;
                case '|': tok = d == '|' ? (++i, TOr) : TBad; return;
                default: break;
            }
            if (c >= '0' && c <= '9') {
                uint64_t v = uint64_t(c - '0');
                bool over = false;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    uint64_t digit = uint64_t(s[i++] - '0');
                    if (v > (UINT64_MAX - digit) / 10) {
                        over = true;
                    } else {
                        v = v * 10 + digit;
                    }
                }
                num = over ? UINT64_MAX : v;
                tok = TNum;
                return;
            }
            tok = TBad;
        }

        uint32_t add(uint8_t op, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint64_t v = 0) {
            nodes.push_back(txt::detail::PluralNode{op, a, b, c, v});
            return uint32_t(nodes.size() - 1);
        }

        static int level(Tok t) {
            switch (t) {
                case TOr: return 0;
                case TAnd: return 1;
                case TEq: case TNe: return 2;
                case TLt: case TGt: case TLe: case TGe: return 3;
                case TAdd: case TSub: return 4;
                case TMul: case TDiv: case TMod: return 5;
                default: return -1;
            }
        }

        static uint8_t op(Tok t) {
            using namespace txt::detail;
            switch (t) {
                case TOr: return PlOr;
                case TAnd: return PlAnd;
                case TEq: return PlEq;
                case TNe: return PlNe;
                case TLt: return PlLt;
                case TGt: return PlGt;
                case TLe: return PlLe;
                case TGe: return PlGe;
                case TAdd: return PlAdd;
                case TSub: return PlSub;
                case TMul: return PlMul;
                case TDiv: return PlDiv;
                default: return PlMod;
            }
        }

        bool ternary(uint32_t& out, uint32_t depth) {
            if (depth > 200 || !binary(out, 0, depth)) {
                return false;
            }
            if (tok != TQuest) {
                return true;
            }
            next();
            uint32_t yes, no;
            if (!ternary(yes, depth + 1) || tok != TColon) {
                return false;
            }
            next();
            if (!ternary(no, depth + 1)) {
                return false;
            }
            out = add(txt::detail::PlIf, out, yes, no);
            return true;
        }

        bool binary(uint32_t& out, int lv, uint32_t depth) {
            if (lv > 5) {
                return unary(out, depth);
            }
            if (!binary(out, lv + 1, depth)) {
                return false;
            }
            while (level(tok) == lv) {
                uint8_t o = op(tok);
                next();
                uint32_t right;
                if (!binary(right, lv + 1, depth)) {
                    return false;
                }
                out = add(o, out, right);
            }
            return true;
        }

        bool unary(uint32_t& out, uint32_t depth) {
            if (depth > 200) {
                return false;
            }
            switch (tok) {
                case TNot: {
                    next();
                    uint32_t a;
                    if (!unary(a, depth + 1)) {
                        return false;
                    }
                    out = add(txt::detail::PlNot, a);
                    return true;
                }
                case TVar: next(); out = add(txt::detail::PlVar); return true;
                case TNum: out = add(txt::detail::PlNum, 0, 0, 0, num); next(); return true;
                case TOpen:
                    next();
                    if (!ternary(out, depth + 1) || tok != TClose) {
                        return false;
                    }
                    next();
                    return true;
                default:
                    return false;
            }
        }
    };

    // The loop and the descent over one text: both accept it with the same
    // nodes (the height check of parse aside, which the descent's caller
    // made after it) or both refuse it at the same token
    void same_reading(std::string_view rule) {
        // the harness's own check, outside the meter: the reading of the
        // catalog below meters the parser, once
        sgcl_fuzz::unmetered off;
        DescentParser d{rule};
        d.next();
        uint32_t root = 0;
        const bool read = d.ternary(root, 0) && d.tok == DescentParser::TEnd;
        txt::detail::PluralParser p(rule);
        txt::detail::PluralRule r;
        const bool ok = p.parse(r);
        if (!read) {
            check(!ok);
            check(p.position() == d.at);
            return;
        }
        // the height pass of parse may refuse what both read
        if (!ok) {
            check(p.position() == d.at);
            return;
        }
        check(r.root == root);
        check(r.nodes.size() == d.nodes.size());
        for (size_t k = 0; k < d.nodes.size(); ++k) {
            const auto& x = r.nodes[k];
            const auto& y = d.nodes[k];
            check(x.op == y.op && x.a == y.a && x.b == y.b && x.c == y.c && x.value == y.value);
        }
    }

    void rule_path(std::string_view in) {
        same_reading(in);
        std::string po = "msgid \"\"\nmsgstr \"Plural-Forms: nplurals=4; plural=";
        for (char ch : in) {
            if (ch == '"' || ch == '\\' || ch == '\n' || ch == '\r' || ch == '\0') {
                break;
            }
            po.push_back(ch);
        }
        po += ";\\n\"\n";
        char* exact = static_cast<char*>(std::malloc(po.size()));
        std::copy(po.begin(), po.end(), exact);
        auto c = txt::detail::parse_po_text(std::string_view(exact, po.size()));
        std::free(exact);
        if (!c) {
            return;
        }
        for (uint64_t n : Ns) {
            check(c->plural_index(n) < c->plural_forms() || c->plural_index(n) == 0);
        }
    }

    void message_path(std::string_view in, const txt::locale& l, uint8_t mode) {
        auto m = txt::detail::MessageParser::make(in, string(in), l);
        if (!m) {
            check(!m.error().message().empty());
            return;
        }
        bool utf = utf8::valid(in);
        txt::value args;
        switch (mode % 4) {
            case 0: args = txt::object{{"n", int64_t(mode) - 100}, {"s", "x"}, {"g", "female"}, {"d", 1700000000000ll}}; break;
            case 1: args = txt::object{{"n", double(mode) / 7.0}, {"s", string(in.substr(0, 8))}, {"d", "2026-10-06T14:05:00Z"}}; break;
            case 2: args = txt::list{1, 2.5, "a", true}; break;
            default: args = txt::object{}; break;
        }
        string out = m->format(args);
        check(!utf || utf8::valid(out.as_string_view()));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    txt::locale l{string(Locales[(mode >> 3) % (sizeof Locales / sizeof Locales[0])])};
    switch (mode % 5) {
        case 0: po_path(rest); break;
        case 1: mo_path(rest); break;
        case 2: rule_path(rest); break;
        default: message_path(rest, l, mode); break;
    }
    return 0;
}
