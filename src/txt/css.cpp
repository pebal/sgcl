//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/css.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/detail/empty.h>   // detail::held: an empty handle's logic_error
#include <sgcl/txt/format.h>
#include <sgcl/txt/html.h>
#include <src/txt/css_state.h>
#include <sgcl/core/detail/small_vector.h>
#include <src/txt/detail/html_tree.h>
#include <src/txt/html_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        namespace {
            // The net of the match (DESIGN 1625, the owner's decision): a
            // call whose matcher the stack cut returns nothing of its result.
            // Thrown in the call's own frame, after the matcher came back up,
            // as the parse's error past its nesting bound is: selector_error,
            // at no place of the selector
            [[noreturn]] SGCL_NOINLINE void css_stack_cut() {
                throw bad_expected_access<selector_error>(
                    selector_error(string("sgcl::txt::css_selector: selectors nested deeper than this thread's stack holds"), 0));
            }

            struct CssSpecificity {
                uint32_t a = 0, b = 0, c = 0;

                bool operator<(const CssSpecificity& o) const noexcept {
                    return a != o.a ? a < o.a : b != o.b ? b < o.b : c < o.c;
                }
            };

            // Selectors 4, 17: of a complex selector the sum over its simple
            // ones, where :is, :not, :has and nth-child of S add the most
            // specific of their list. Walked with a stack of the lists open,
            // not by recursion: the nesting is the text's (CssParser lets it
            // go 32 deep); 8 open lists are kept on the stack, more on the heap
            CssSpecificity specificity_of(const CssComplex& top) noexcept {
                struct Open {
                    CssSpan<CssComplex> list;
                    size_t complex = 0, compound = 0, simple = 0;
                    CssSpecificity best;   // of the list's complexes walked
                    CssSpecificity sum;    // of the complex being walked
                };
                sgcl::detail::SmallVector<Open, 8> open;
                open.push_back(Open{CssSpan<CssComplex>{&top, 1}});
                for (;;) {
                    Open& w = open[open.size() - 1];
                    if (w.complex == w.list.size()) {
                        const CssSpecificity best = w.best;
                        open.resize(open.size() - 1);
                        if (open.empty()) {
                            return best;
                        }
                        CssSpecificity& sum = open[open.size() - 1].sum;
                        sum.a += best.a;
                        sum.b += best.b;
                        sum.c += best.c;
                        continue;
                    }
                    const CssComplex& x = w.list[w.complex];
                    if (w.compound == x.compounds.size()) {
                        if (w.best < w.sum) {
                            w.best = w.sum;
                        }
                        w.sum = {};
                        w.compound = 0;
                        ++w.complex;
                        continue;
                    }
                    const CssCompound& compound = x.compounds[w.compound];
                    if (w.simple == compound.simple.size()) {
                        w.simple = 0;
                        ++w.compound;
                        continue;
                    }
                    const CssSimpleSelector& simple = compound.simple[w.simple++];
                    switch (simple.kind) {
                        case CssSimple::id:
                            ++w.sum.a;
                            break;
                        case CssSimple::type:
                            ++w.sum.c;
                            break;
                        case CssSimple::universal:
                        case CssSimple::where:
                            break;
                        case CssSimple::nth_child:
                        case CssSimple::nth_last_child:
                            ++w.sum.b;
                            open.push_back(Open{simple.list});   // `w` is not used past this
                            break;
                        case CssSimple::not_:
                        case CssSimple::is:
                        case CssSimple::has:
                            open.push_back(Open{simple.list});
                            break;
                        default:   // a class, an attribute, a pseudo-class
                            ++w.sum.b;
                            break;
                    }
                }
            }
        }
    }

    size_t css_selector::size() const {
        detail::held(_d, "txt::css_selector");
        return _d->list.size();
    }

    namespace detail {
        uint32_t css_specificity(const CssSelectorData& d, size_t i) noexcept {
            if (i >= d.list.size()) {
                return 0;
            }
            CssSpecificity s = specificity_of(d.list[i]);
            return std::min<uint32_t>(s.a, 255) << 16 | std::min<uint32_t>(s.b, 255) << 8 | std::min<uint32_t>(s.c, 255);
        }
    }

    uint32_t css_selector::specificity(size_t i) const {
        detail::held(_d, "txt::css_selector");
        return detail::css_specificity(*_d, i);
    }

    bool css_selector::matches(const html_node& element, size_t i) const {
        detail::held(_d, "txt::css_selector");
        const detail::HtmlNodeData* n = detail::HtmlBuilder::data(element);
        if (i >= _d->list.size() || !n || n->kind != detail::html::KElement) {
            return false;
        }
        detail::CssMatcher m{nullptr};
        const bool hit = m.complex(_d->list[i], n);
        if (m.cut()) [[unlikely]] {
            detail::css_stack_cut();
        }
        return hit;
    }

    bool css_selector::matches(const html_node& element) const {
        detail::held(_d, "txt::css_selector");
        const detail::HtmlNodeData* n = detail::HtmlBuilder::data(element);
        if (!n || n->kind != detail::html::KElement) {
            return false;
        }
        detail::CssMatcher m{nullptr};
        const bool hit = m.in_list(_d->list, n);
        if (m.cut()) [[unlikely]] {
            detail::css_stack_cut();
        }
        return hit;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        bool CssParser::parse(CssParsedVector<CssParsedComplex>& out) noexcept {
            if (!_list(out, false, false)) {
                return false;
            }
            _space();
            if (_i != _s.size()) {
                return _fail(_s[_i] == ')' ? "a ')' with no '(' before it" : "a selector expected", _i);
            }
            if (_chain(out) > MaxChain) {
                return _fail("more than 256 compounds chained in a selector (those of the selectors nested "
                             "in it counted)", 0);
            }
            return true;
        }

        size_t CssParser::_chain(const CssParsedVector<CssParsedComplex>& list) noexcept {
            size_t most = 0;
            for (const CssParsedComplex& c : list) {
                const size_t count = c.compounds.size();
                for (size_t j = 0; j < count; ++j) {
                    size_t nested = 0;
                    for (const CssParsedSimple& s : c.compounds[j].simple) {
                        // rules-lint: ok 32 levels: the selectors nested in a compound, which _list refused past MaxDepth before this runs
                        nested = std::max(nested, _chain(s.list));
                    }
                    most = std::max(most, count - j + nested);
                }
            }
            return most;
        }

        bool CssParser::_fail(const char* message, size_t where) noexcept {
            if (!why) {
                why = message;
                at = where;
            }
            return false;
        }

        void CssParser::_escape(std::string& out) noexcept {
            ++_i;   // the backslash
            auto hex = [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            };
            if (hex(_peek())) {
                uint32_t v = 0;
                int n = 0;
                while (n < 6 && hex(_peek())) {
                    char c = _s[_i++];
                    v = v * 16 + uint32_t(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
                    ++n;
                }
                if (_more() && _white(_s[_i])) {
                    _i += (_s[_i] == '\r' && _peek(1) == '\n') ? 2 : 1;
                }
                if (v == 0 || (v >= 0xD800 && v <= 0xDFFF) || v > 0x10FFFF) {
                    v = 0xFFFD;
                }
                char buf[4];
                out.append(buf, utf8::encode(char32_t(v), buf));
                return;
            }
            if (!_more()) {
                out.append("\xEF\xBF\xBD");   // U+FFFD
                return;
            }
            size_t n = utf8::decode(_s, _i).second;
            out.append(_s.substr(_i, n));
            _i += n;
        }

        bool CssParser::_string(std::string& out) noexcept {
            char quote = _s[_i++];
            while (_more() && _s[_i] != quote) {
                if (_s[_i] == '\n') {
                    return _fail("a line break inside a quoted value", _i);
                }
                if (_s[_i] == '\\') {
                    if (_peek(1) == '\n') {
                        _i += 2;
                        continue;
                    }
                    _escape(out);
                    continue;
                }
                out.push_back(_s[_i++]);
            }
            if (!_more()) {
                return _fail("a quoted value with no closing quote", _i);
            }
            ++_i;
            return true;
        }

        auto CssParser::_lower(std::string s) noexcept -> std::string {
            for (auto& c : s) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
            }
            return s;
        }

        bool CssParser::_list(CssParsedVector<CssParsedComplex>& out, bool relative, bool forgiving) noexcept {
            if (++_depth > MaxDepth) {
                return _fail("selectors nested more than 32 deep", _i);
            }
            for (;;) {
                _space();
                size_t start = _i;
                CssParsedComplex c;
                const char* saved = why;
                const int depth = _depth;
                if (_complex(c, relative)) {
                    out.push_back(std::move(c));
                } else if (forgiving && !saved) {
                    // skip to the next comma or the closing parenthesis at
                    // this level; the lists the dropped selector opened
                    // closed with it (each failure left its level counted:
                    // 32 ":is(:not(), a)" in a row were refused)
                    why = nullptr;
                    _depth = depth;
                    _i = start;
                    int level = 0;
                    while (_more() && !(level == 0 && (_s[_i] == ',' || _s[_i] == ')'))) {
                        level += _s[_i] == '(' ? 1 : _s[_i] == ')' ? -1 : 0;
                        ++_i;
                    }
                } else {
                    return false;
                }
                _space();
                if (_peek() != ',') {
                    break;
                }
                ++_i;
            }
            --_depth;
            if (out.empty() && !forgiving) {
                return _fail("a selector expected", _i);
            }
            return true;
        }

        bool CssParser::_complex(CssParsedComplex& c, bool relative) noexcept {
            _space();
            CssCombinator lead = CssCombinator::none;
            if (relative) {
                lead = CssCombinator::descendant;
                if (_combinator(lead)) {
                    _space();
                }
            }
            for (;;) {
                CssParsedCompound compound;
                if (!_compound(compound)) {
                    return false;
                }
                c.compounds.push_back(std::move(compound));
                c.combinators.push_back(c.combinators.empty() ? lead : _pending);
                size_t before = _i;
                _space();
                bool white = _i > before;
                CssCombinator k;
                if (_combinator(k)) {
                    _space();
                    _pending = k;
                    continue;
                }
                if (white && _more() && _peek() != ',' && _peek() != ')') {
                    _pending = CssCombinator::descendant;
                    continue;
                }
                return true;
            }
        }

        bool CssParser::_compound(CssParsedCompound& out) noexcept {
            size_t start = _i;
            std::string name;
            if (_peek() == '*') {
                ++_i;
                out.simple.push_back(CssParsedSimple{CssSimple::universal});
            } else if (_ident(name)) {
                CssParsedSimple t;
                t.kind = CssSimple::type;
                t.name = name;   // the case is settled at matching: HTML's elements without it
                out.simple.push_back(std::move(t));
            }
            if (_peek() == '|') {
                return _fail("namespaces in selectors are not supported", _i);
            }
            for (;;) {
                char c = _peek();
                if (c == '#') {
                    ++_i;
                    CssParsedSimple s;
                    s.kind = CssSimple::id;
                    if (!_ident(s.name) && !_name_digits(s.name)) {
                        return _fail("a name expected after '#'", _i);
                    }
                    out.simple.push_back(std::move(s));
                } else if (c == '.') {
                    ++_i;
                    CssParsedSimple s;
                    s.kind = CssSimple::klass;
                    if (!_ident(s.name)) {
                        return _fail("a class name expected after '.'", _i);
                    }
                    out.simple.push_back(std::move(s));
                } else if (c == '[') {
                    if (!_attribute(out)) {
                        return false;
                    }
                } else if (c == ':') {
                    if (_peek(1) == ':') {
                        return _fail("a pseudo-element selects no element", _i);
                    }
                    if (!_pseudo(out)) {
                        return false;
                    }
                } else {
                    break;
                }
            }
            if (_i == start) {
                return _fail(_more() ? "a selector expected" : "a selector expected at the end", _i);
            }
            return true;
        }

        bool CssParser::_attribute(CssParsedCompound& out) noexcept {
            ++_i;   // [
            _space();
            CssParsedSimple s;
            s.kind = CssSimple::attribute;
            if (_peek() == '|' || _peek() == '*') {
                return _fail("namespaces in selectors are not supported", _i);
            }
            if (!_ident(s.name)) {
                return _fail("an attribute's name expected after '['", _i);
            }
            s.name = _lower(s.name);
            if (_peek() == '|' && _peek(1) != '=') {
                return _fail("namespaces in selectors are not supported", _i);
            }
            _space();
            char c = _peek();
            if (c == ']') {
                ++_i;
                out.simple.push_back(std::move(s));
                return true;
            }
            if (c == '=') {
                s.op = CssAttr::equals;
                ++_i;
            } else if ((c == '~' || c == '|' || c == '^' || c == '$' || c == '*') && _peek(1) == '=') {
                s.op = c == '~' ? CssAttr::includes : c == '|' ? CssAttr::dash : c == '^' ? CssAttr::prefix
                     : c == '$' ? CssAttr::suffix : CssAttr::substring;
                _i += 2;
            } else {
                return _fail("']' or an operator (=, ~=, |=, ^=, $=, *=) expected", _i);
            }
            _space();
            if (_peek() == '"' || _peek() == '\'') {
                if (!_string(s.value)) {
                    return false;
                }
            } else if (!_ident(s.value)) {
                return _fail("a value expected: an identifier or a quoted string", _i);
            }
            _space();
            if (_peek() == 'i' || _peek() == 'I' || _peek() == 's' || _peek() == 'S') {
                (_peek() | 32) == 'i' ? s.icase = true : s.scase = true;
                ++_i;
                _space();
            }
            if (_peek() != ']') {
                return _fail("']' expected", _i);
            }
            ++_i;
            out.simple.push_back(std::move(s));
            return true;
        }

        bool CssParser::_nth(int& a, int& b) noexcept {
            _space();
            std::string word;
            size_t start = _i;
            auto number = [&](int& v, bool& had) {
                had = false;
                long long x = 0;
                while (_more() && _s[_i] >= '0' && _s[_i] <= '9') {
                    x = x * 10 + (_s[_i++] - '0');
                    x = x > 100000000 ? 100000000 : x;
                    had = true;
                }
                v = int(x);
            };
            int sign = 1;
            if (_peek() == '+' || _peek() == '-') {
                sign = _peek() == '-' ? -1 : 1;
                ++_i;
            }
            if ((_peek() | 32) == 'o' || (_peek() | 32) == 'e') {
                std::string w;
                _ident(w);
                w = _lower(w);
                if (sign == -1 || _i - start != w.size() || (w != "odd" && w != "even")) {
                    return _fail("odd, even or An+B expected", start);
                }
                a = 2;
                b = w == "odd" ? 1 : 0;
                _space();
                return true;
            }
            int coefficient = 0;
            bool had = false;
            number(coefficient, had);
            if ((_peek() | 32) == 'n') {
                ++_i;
                a = sign * (had ? coefficient : 1);
                _space();
                if (_peek() == '+' || _peek() == '-') {
                    int s2 = _peek() == '-' ? -1 : 1;
                    ++_i;
                    _space();
                    int v = 0;
                    bool h2 = false;
                    number(v, h2);
                    if (!h2) {
                        return _fail("a number expected after the sign of An+B", _i);
                    }
                    b = s2 * v;
                } else {
                    b = 0;
                }
                _space();
                return true;
            }
            if (!had) {
                return _fail("odd, even or An+B expected", start);
            }
            a = 0;
            b = sign * coefficient;
            _space();
            return true;
        }

        bool css_user_state(std::string_view name) noexcept {
            // what a user or a browser decides: never so in a document read from text
            static constexpr std::string_view Names[] = {
                "visited", "hover", "active", "focus", "focus-within", "focus-visible", "target", "target-within",
                "indeterminate", "default", "valid", "invalid", "in-range", "out-of-range", "placeholder-shown",
                "playing", "paused", "current", "past", "future", "user-invalid",
            };
            for (std::string_view n : Names) {
                if (name == n) {
                    return true;
                }
            }
            return false;
        }

        bool CssParser::_pseudo(CssParsedCompound& out) noexcept {
            size_t at_colon = _i;
            ++_i;   // :
            std::string name;
            if (!_ident(name)) {
                return _fail("a pseudo-class's name expected after ':'", _i);
            }
            name = _lower(name);
            CssParsedSimple s;
            bool function = _peek() == '(';
            struct Plain {
                const char* name;
                CssSimple kind;
            };
            static constexpr Plain Plains[] = {
                {"root", CssSimple::root}, {"scope", CssSimple::scope}, {"empty", CssSimple::empty},
                {"first-child", CssSimple::first_child}, {"last-child", CssSimple::last_child},
                {"only-child", CssSimple::only_child}, {"first-of-type", CssSimple::first_of_type},
                {"last-of-type", CssSimple::last_of_type}, {"only-of-type", CssSimple::only_of_type},
                {"link", CssSimple::any_link}, {"any-link", CssSimple::any_link}, {"checked", CssSimple::checked},
                {"disabled", CssSimple::disabled}, {"enabled", CssSimple::enabled},
                {"required", CssSimple::required}, {"optional", CssSimple::optional_},
                {"read-only", CssSimple::read_only}, {"read-write", CssSimple::read_write},
                {"defined", CssSimple::defined},
            };
            if (!function) {
                for (const Plain& p : Plains) {
                    if (name == p.name) {
                        s.kind = p.kind;
                        out.simple.push_back(std::move(s));
                        return true;
                    }
                }
                if (css_user_state(name)) {
                    s.kind = CssSimple::never;
                    out.simple.push_back(std::move(s));
                    return true;
                }
                if (name == "before" || name == "after" || name == "first-line" || name == "first-letter") {
                    return _fail("a pseudo-element selects no element", at_colon);
                }
                return _fail("a pseudo-class this does not know", at_colon);
            }
            ++_i;   // (
            if (name == "not" || name == "is" || name == "matches" || name == "where" || name == "has") {
                s.kind = name == "not" ? CssSimple::not_ : name == "where" ? CssSimple::where
                       : name == "has" ? CssSimple::has : CssSimple::is;
                bool forgiving = s.kind == CssSimple::is || s.kind == CssSimple::where;
                bool has = s.kind == CssSimple::has;
                // Selectors 4, the relational pseudo-class: :has is not
                // valid within :has (through :is, :not, :where and
                // nth-child of S too); each level would walk the subtree
                // of every element the level above walks, D^4/24 for
                // :has(:has(:has(:has(a)))) over D nested elements
                if (has && _in_has) {
                    return _fail("a :has inside a :has", at_colon);
                }
                _in_has += has;
                bool read = _list(s.list, has, forgiving);
                _in_has -= has;
                if (!read) {
                    return false;
                }
            } else if (name == "nth-child" || name == "nth-last-child" || name == "nth-of-type"
                       || name == "nth-last-of-type") {
                s.kind = name == "nth-child" ? CssSimple::nth_child : name == "nth-last-child" ? CssSimple::nth_last_child
                       : name == "nth-of-type" ? CssSimple::nth_of_type : CssSimple::nth_last_of_type;
                if (!_nth(s.a, s.b)) {
                    return false;
                }
                std::string of;
                size_t mark = _i;
                if ((s.kind == CssSimple::nth_child || s.kind == CssSimple::nth_last_child) && _ident(of)
                    && _lower(of) == "of") {
                    if (!_list(s.list, false, false)) {
                        return false;
                    }
                } else {
                    _i = mark;
                }
            } else if (name == "lang") {
                s.kind = CssSimple::lang;
                _space();
                if (_peek() == '"' || _peek() == '\'') {
                    if (!_string(s.value)) {
                        return false;
                    }
                } else if (!_ident(s.value)) {
                    return _fail("a language expected in :lang()", _i);
                }
                s.value = _lower(s.value);
                _space();
            } else {
                return _fail("a pseudo-class this does not know", at_colon);
            }
            _space();
            if (_peek() != ')') {
                return _fail("')' expected", _i);
            }
            ++_i;
            out.simple.push_back(std::move(s));
            return true;
        }

        namespace {
            // css_scratch_take's block: 4 KB a thread, which the tree of a
            // selector of practice fits in (that of "div.item > a[href]:not(.x)"
            // takes 1.2 KB with the room its vectors outgrew), bumped while a
            // parse runs and empty again when css_compile returns
            struct CssScratch {
                static constexpr size_t Size = 4096;
                alignas(16) std::byte bytes[Size];
                size_t used = 0;
                bool active = false;
            };

            thread_local CssScratch css_scratch;

            // css_compile's: the block for the tree of this parse
            struct CssScratchUse {
                CssScratchUse() noexcept {
                    css_scratch.active = true;
                }

                ~CssScratchUse() {
                    css_scratch.active = false;
                    css_scratch.used = 0;
                }

                CssScratchUse(const CssScratchUse&) = delete;
                CssScratchUse& operator=(const CssScratchUse&) = delete;
            };
        }

        void* css_scratch_take(size_t bytes) {
            CssScratch& s = css_scratch;
            const size_t rounded = (bytes + 15) & ~size_t(15);
            if (s.active && rounded >= bytes && rounded <= CssScratch::Size - s.used) {
                void* p = s.bytes + s.used;
                s.used += rounded;
                return p;
            }
            return ::operator new(bytes);
        }

        void css_scratch_give(void* p, size_t bytes) noexcept {
            CssScratch& s = css_scratch;
            auto* b = static_cast<std::byte*>(p);
            if (b >= s.bytes && b < s.bytes + CssScratch::Size) {
                // the last one taken is taken back (a vector's block given
                // back right after its first use); the rest waits for the
                // end of the parse
                if (b + ((bytes + 15) & ~size_t(15)) == s.bytes + s.used) {
                    s.used = size_t(b - s.bytes);
                }
                return;
            }
            ::operator delete(p);
        }

        namespace {
            // The parsed tree laid out in the block of a CssSelectorData: the
            // complexes, the compounds and the simple selectors (words), then
            // the combinators and the bytes of the names and values. Each
            // nested list is a job of a stack, not a call (the nesting is the
            // selector's, 32 deep at most)
            struct CssLayout {
                size_t complexes = 0, compounds = 0, simples = 0, combinators = 0, chars = 0;

                size_t bytes() const noexcept {
                    return complexes * sizeof(CssComplex) + compounds * sizeof(CssCompound)
                         + simples * sizeof(CssSimpleSelector) + combinators * sizeof(CssCombinator) + chars;
                }
            };

            static_assert(sizeof(CssComplex) % alignof(CssCompound) == 0 && sizeof(CssCompound) % alignof(CssSimpleSelector) == 0
                          && alignof(CssComplex) <= alignof(uint64_t) && alignof(CssSimpleSelector) <= alignof(uint64_t)
                          && sizeof(CssCombinator) == 1, "the block's runs follow each other aligned");

            CssLayout css_layout(const CssParsedVector<CssParsedComplex>& top) {
                CssLayout n;
                sgcl::detail::SmallVector<const CssParsedVector<CssParsedComplex>*, 16> lists;
                lists.push_back(&top);
                while (!lists.empty()) {
                    const CssParsedVector<CssParsedComplex>& list = *lists[lists.size() - 1];
                    lists.resize(lists.size() - 1);
                    n.complexes += list.size();
                    for (const CssParsedComplex& c : list) {
                        n.compounds += c.compounds.size();
                        n.combinators += c.combinators.size();
                        for (const CssParsedCompound& m : c.compounds) {
                            n.simples += m.simple.size();
                            for (const CssParsedSimple& s : m.simple) {
                                n.chars += s.name.size() + s.value.size();
                                if (!s.list.empty()) {
                                    lists.push_back(&s.list);
                                }
                            }
                        }
                    }
                }
                return n;
            }

            void css_lay_out(CssSelectorData& d, const CssParsedVector<CssParsedComplex>& top) {
                const CssLayout n = css_layout(top);
                d.block = dynamic_array<uint64_t>((n.bytes() + sizeof(uint64_t) - 1) / sizeof(uint64_t));
                auto* complexes = reinterpret_cast<CssComplex*>(d.block.data());
                auto* compounds = reinterpret_cast<CssCompound*>(complexes + n.complexes);
                auto* simples = reinterpret_cast<CssSimpleSelector*>(compounds + n.compounds);
                auto* combinators = reinterpret_cast<CssCombinator*>(simples + n.simples);
                auto* chars = reinterpret_cast<char*>(combinators + n.combinators);
                auto keep = [&chars](const std::string& from) {
                    if (from.empty()) {
                        return std::string_view();
                    }
                    sgcl::detail::copy_bytes(chars, from.data(), from.size());
                    std::string_view kept(chars, from.size());
                    chars += from.size();
                    return kept;
                };
                struct Job {
                    const CssParsedVector<CssParsedComplex>* from;
                    CssSpan<CssComplex>* to;
                };
                sgcl::detail::SmallVector<Job, 16> jobs;
                jobs.push_back({&top, &d.list});
                while (!jobs.empty()) {
                    const Job job = jobs[jobs.size() - 1];
                    jobs.resize(jobs.size() - 1);
                    *job.to = {complexes, job.from->size()};
                    for (const CssParsedComplex& c : *job.from) {
                        ::new (static_cast<void*>(complexes++))
                            CssComplex{{compounds, c.compounds.size()}, {combinators, c.combinators.size()}};
                        for (CssCombinator k : c.combinators) {
                            ::new (static_cast<void*>(combinators++)) CssCombinator(k);
                        }
                        for (const CssParsedCompound& m : c.compounds) {
                            ::new (static_cast<void*>(compounds++)) CssCompound{{simples, m.simple.size()}};
                            for (const CssParsedSimple& s : m.simple) {
                                auto* f = ::new (static_cast<void*>(simples++))
                                    CssSimpleSelector{s.kind, s.op, s.icase, s.scase, s.a, s.b, keep(s.name), keep(s.value), {}};
                                if (!s.list.empty()) {
                                    jobs.push_back({&s.list, &f->list});
                                }
                            }
                        }
                    }
                }
            }
        }

        expected<tracked_ptr<const CssSelectorData>, selector_error> css_compile(std::string_view text, const string* kept) noexcept {
            CssScratchUse scratch;   // before the tree: the tree gives its room back first
            CssParsedVector<CssParsedComplex> parsed;
            CssParser p(text);
            if (!p.parse(parsed)) {
                return unexpected(selector_error(
                    format("sgcl::txt::css_selector: {} (at byte {} of the selector)", p.why, p.at), p.at));
            }
            auto d = make_tracked<CssSelectorData>();
            css_lay_out(*d, parsed);
            if (kept) {
                d->text = *kept;
            }
            return tracked_ptr<const CssSelectorData>(std::move(d));
        }
    }

    expected<css_selector, selector_error> css_selector::parse(const string& text) noexcept {
        auto d = detail::css_compile(text.as_string_view(), &text);
        if (!d) {
            return unexpected(d.error());
        }
        return css_selector(*d);
    }

    auto css_selector::text() const -> const string& {
        detail::held(_d, "txt::css_selector");
        return _d->text;
    }
}

namespace sgcl::inline v1::txt::detail {
    bool css_select_counted(const CssSelectorData& d, const HtmlNodeData* s, std::vector<const HtmlNodeData*>& out,
                            size_t& work, size_t most) {
        if (!s) {
            return true;
        }
        CssMatcher m{s->kind == html::KElement ? s : nullptr};
        std::vector<const HtmlNodeData*> stack;
        for (size_t k = s->children.size(); k-- > 0;) {
            stack.push_back(HtmlBuilder::data(s->children[k]));
        }
        while (!stack.empty()) {
            const HtmlNodeData* n = stack.back();
            stack.pop_back();
            if (n->kind == html::KElement) {
                ++m._visited;
                const size_t steps = m._steps, bytes = m._bytes;
                const bool hit = m.in_list(d.list, n);
                if (m.cut()) {
                    return false;   // the net (DESIGN 1625): as past the work bound
                }
                if (hit) {
                    out.push_back(n);
                }
                work += 1 + n->attrs.size() + (m._steps - steps) + (m._bytes - bytes) / 16;
                if (work > most) {
                    return false;
                }
            }
            for (size_t k = n->children.size(); k-- > 0;) {
                stack.push_back(HtmlBuilder::data(n->children[k]));
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::txt {
    void css_selector::_walk_erased(const html_node& scope, void* take, bool (*each)(void*, const html_node&)) const {
        detail::held(_d, "txt::css_selector");
        const detail::HtmlNodeData* s = detail::HtmlBuilder::data(scope);
        if (!s) {
            return;
        }
        detail::CssMatcher m{s->kind == detail::html::KElement ? s : nullptr};
        std::vector<const detail::HtmlNodeData*> stack;
        for (size_t k = s->children.size(); k-- > 0;) {
            stack.push_back(detail::HtmlBuilder::data(s->children[k]));
        }
        while (!stack.empty()) {
            const detail::HtmlNodeData* d = stack.back();
            stack.pop_back();
            if (d->kind == detail::html::KElement) {
                ++m._visited;
                const bool hit = m.in_list(_d->list, d);
                if (m.cut()) [[unlikely]] {
                    detail::css_stack_cut();   // what the walk handed on goes with the caller's frame
                }
                if (hit && !each(take, d->parent->children[d->index])) {
                    return;
                }
            }
            for (size_t k = d->children.size(); k-- > 0;) {
                stack.push_back(detail::HtmlBuilder::data(d->children[k]));
            }
        }
    }
}

namespace sgcl::inline v1::txt {
    vector<html_node> css_selector::select(const html_node& scope) const {
        detail::held(_d, "txt::css_selector");
        vector<html_node> out;
        _walk(scope, [&](const html_node& e) {
            out.push_back(e);
            return true;
        });
        return out;
    }

    html_node css_selector::select_first(const html_node& scope) const {
        detail::held(_d, "txt::css_selector");
        html_node found;
        _walk(scope, [&](const html_node& e) {
            found = e;
            return false;
        });
        return found;
    }

    // The selections of an element and of a document by a selector's text:
    // the text is a literal of the program, read here, and a malformed one
    // throws bad_expected_access<selector_error>; a selector from outside is
    // read by css_selector::parse and asked by its own members
    vector<html_node> html_node::select(string_view selector) const {
        return detail::CssAccess::make(detail::css_compile(selector).value()).select(*this);
    }

    html_node html_node::select_first(string_view selector) const {
        return detail::CssAccess::make(detail::css_compile(selector).value()).select_first(*this);
    }

    bool html_node::matches(string_view selector) const {
        return detail::CssAccess::make(detail::css_compile(selector).value()).matches(*this);
    }

    vector<html_node> html_document::select(string_view selector) const {
        return root().select(selector);
    }

    html_node html_document::select_first(string_view selector) const {
        return root().select_first(selector);
    }
}

namespace sgcl::inline v1::txt {
    auto css_selector::select(const html_document& doc) const -> vector<html_node> {
        detail::held(_d, "txt::css_selector");
        return select(doc.root());
    }
}
