//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/css.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN), and the reading and the matching
// of selectors, the library's alone (DESIGN 571 addendum)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/html.h>
#include <src/txt/detail/html_tree.h>
#include <src/txt/html_state.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <src/core/detail/stack_guard.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <new>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        struct CssParsedComplex;

        enum class CssSimple : uint8_t {
            type, universal, id, klass, attribute,
            root, scope, empty, first_child, last_child, only_child, first_of_type, last_of_type, only_of_type,
            nth_child, nth_last_child, nth_of_type, nth_last_of_type,
            not_, is, where, has, any_link, checked, disabled, enabled, required, optional_, read_only, read_write,
            lang, defined, never,
        };

        enum class CssAttr : uint8_t { exists, equals, includes, dash, prefix, suffix, substring };

        enum class CssCombinator : uint8_t { none, descendant, child, next, subsequent };

        // The parser's scratch: while css_compile runs, the vectors of the
        // parsed tree take their room from a block of the thread's own,
        // which is the room of the next parse once the tree is laid out
        // (css_lay_out) and gone; what does not fit comes from the heap. A
        // selector of practice parses without a call to the allocator
        SGCL_API void* css_scratch_take(size_t bytes);
        SGCL_API void css_scratch_give(void* p, size_t bytes) noexcept;

        template<class T>
        struct CssScratchAlloc {
            using value_type = T;

            CssScratchAlloc() noexcept = default;

            template<class U>
            CssScratchAlloc(const CssScratchAlloc<U>&) noexcept {
            }

            T* allocate(size_t n) {
                if (n > size_t(-1) / sizeof(T)) {
                    // rules-lint: ok X1: std::allocator's contract past max_size; the one user, std::vector (CssParsedVector), refuses a size past max_size() with length_error before it allocates
                    throw std::bad_array_new_length();
                }
                return static_cast<T*>(css_scratch_take(n * sizeof(T)));
            }

            void deallocate(T* p, size_t n) noexcept {
                css_scratch_give(p, n * sizeof(T));
            }

            friend bool operator==(const CssScratchAlloc&, const CssScratchAlloc&) noexcept {
                return true;
            }
        };

        template<class T>
        using CssParsedVector = std::vector<T, CssScratchAlloc<T>>;

        // The selector as the parser builds it
        struct CssParsedSimple {
            CssSimple kind = CssSimple::universal;
            CssAttr op = CssAttr::exists;
            bool icase = false;        // [a=v i], or the attribute's value is case-blind in HTML
            bool scase = false;        // [a=v s]
            std::string name;          // a type's or an attribute's name, lowercased; a class, an id
            std::string value;
            int a = 0, b = 0;          // An+B
            CssParsedVector<CssParsedComplex> list;   // of :is, :where, :not, :has, nth-child of S
        };

        struct CssParsedCompound {
            CssParsedVector<CssParsedSimple> simple;
        };

        // compounds[k] is joined to compounds[k - 1] by combinators[k];
        // combinators[0] leads a relative selector (of :has), else none
        struct CssParsedComplex {
            CssParsedVector<CssParsedCompound> compounds;
            CssParsedVector<CssCombinator> combinators;
        };

        // A run of the selector's block (CssSelectorData::block)
        template<class T>
        struct CssSpan {
            const T* first = nullptr;
            size_t count = 0;

            const T* begin() const noexcept { return first; }
            const T* end() const noexcept { return first + count; }
            size_t size() const noexcept { return count; }
            bool empty() const noexcept { return count == 0; }
            const T& operator[](size_t i) const noexcept { return first[i]; }
        };

        // And as it is kept and matched: the parsed tree laid out in one
        // block of managed memory (css_compile), the same fields with runs
        // of the block for the vectors and views of it for the names. The
        // tree in vectors held each list, compound, simple selector and long
        // name in a block of the C heap of its own, out of the collector's
        // sight, freed one by one by the destructor in the sweep: 880 bytes
        // in 9 blocks for "div.item > a[href]:not(.x)", against 64 managed,
        // and a parse loop held some 30 000 of them between cycles
        // (perf-txt 2026-10-18)
        struct CssComplex;

        struct CssSimpleSelector {
            CssSimple kind = CssSimple::universal;
            CssAttr op = CssAttr::exists;
            bool icase = false;
            bool scase = false;
            int a = 0, b = 0;
            std::string_view name;
            std::string_view value;
            CssSpan<CssComplex> list;
        };

        struct CssCompound {
            CssSpan<CssSimpleSelector> simple;
        };

        struct CssComplex {
            CssSpan<CssCompound> compounds;
            CssSpan<CssCombinator> combinators;
        };

        //----------------------------------------------------------------
        // reading
        //----------------------------------------------------------------
        class CssParser {
        public:
            SGCL_INLINE_HOT explicit CssParser(std::string_view s) noexcept
            : _s(s) {
            }

            // The whole text a selector list; the byte and the sentence of
            // the first fault otherwise
            SGCL_API bool parse(CssParsedVector<CssParsedComplex>& out) noexcept;

            // Matching recurses once per compound, right to left, and into the
            // selectors nested in a compound: the deepest it goes, each
            // compound counted with the compounds to its right (matched
            // before it) and with the deepest chain nested in it. Past
            // MaxChain a selector from outside would end the thread's stack
            // (a text of 100 000 compounds "a a a …"): 256 levels of frames
            // under 1 KB, detail::InputDepthBudget's
            static constexpr size_t MaxChain = 256;

            SGCL_API static size_t _chain(const CssParsedVector<CssParsedComplex>& list) noexcept;

            const char* why = nullptr;
            size_t at = 0;

        private:
            static constexpr int MaxDepth = 32;

            SGCL_API bool _fail(const char* message, size_t where) noexcept;

            SGCL_INLINE_HOT bool _more() const noexcept {
                return _i < _s.size();
            }

            SGCL_INLINE_HOT char _peek(size_t k = 0) const noexcept {
                return _i + k < _s.size() ? _s[_i + k] : '\0';
            }

            static bool _white(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
            }

            // hot: called per token (regression analysis 2026-10-14, css.parse)
            SGCL_INLINE_HOT void _space() noexcept {
                for (;;) {
                    while (_more() && _white(_s[_i])) {
                        ++_i;
                    }
                    if (_peek() == '/' && _peek(1) == '*') {   // a comment
                        size_t end = _s.find("*/", _i + 2);
                        _i = end == std::string_view::npos ? _s.size() : end + 2;
                        continue;
                    }
                    return;
                }
            }

            static bool _name_start(unsigned char c) noexcept {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
            }

            static bool _name_char(unsigned char c) noexcept {
                return _name_start(c) || (c >= '0' && c <= '9') || c == '-';
            }

            bool _escape_starts(size_t k = 0) const noexcept {
                return _peek(k) == '\\' && _i + k + 1 < _s.size() && _s[_i + k + 1] != '\n';
            }

            // CSS Syntax 4.3.7: a code point after a backslash, or up to six
            // hex digits and one white space after them
            SGCL_API void _escape(std::string& out) noexcept;

            // An identifier (CSS Syntax 4.3.9, 4.3.11): a name, which may
            // start with one hyphen or two and hold escapes
            // hot: called per token (regression analysis 2026-10-14, css.parse)
            SGCL_INLINE_HOT bool _ident(std::string& out) noexcept {
                size_t start = _i;
                bool ok = false;
                if (_peek() == '-') {
                    ok = _name_start(uint8_t(_peek(1))) || _peek(1) == '-' || _escape_starts(1);
                } else {
                    ok = _name_start(uint8_t(_peek())) || _escape_starts();
                }
                if (!ok) {
                    return false;
                }
                while (_more()) {
                    if (_escape_starts()) {
                        _escape(out);
                    } else if (_name_char(uint8_t(_s[_i]))) {
                        size_t n = uint8_t(_s[_i]) < 0x80 ? 1 : utf8::decode(_s, _i).second;
                        out.append(_s.substr(_i, n));
                        _i += n;
                    } else {
                        break;
                    }
                }
                return _i > start;
            }

            // a quoted string, its escapes taken
            SGCL_API bool _string(std::string& out) noexcept;

            SGCL_API static std::string _lower(std::string s) noexcept;

            // a selector list; `relative`: each may start with a combinator
            // (:has); `forgiving`: :is and :where drop what they cannot read
            SGCL_API bool _list(CssParsedVector<CssParsedComplex>& out, bool relative, bool forgiving) noexcept;

            // hot: called per token (regression analysis 2026-10-14, css.parse)
            SGCL_INLINE_HOT bool _combinator(CssCombinator& k) noexcept {
                char c = _peek();
                if (c == '>') {
                    k = CssCombinator::child;
                } else if (c == '+') {
                    k = CssCombinator::next;
                } else if (c == '~') {
                    k = CssCombinator::subsequent;
                } else {
                    return false;
                }
                ++_i;
                return true;
            }

            SGCL_API bool _complex(CssParsedComplex& c, bool relative) noexcept;

            SGCL_API bool _compound(CssParsedCompound& out) noexcept;

            // an id of digits after '#', which a hash token allows
            // hot: called per token (regression analysis 2026-10-14, css.parse)
            SGCL_INLINE_HOT bool _name_digits(std::string& out) noexcept {
                size_t start = _i;
                while (_more() && (_name_char(uint8_t(_s[_i])) || _escape_starts())) {
                    if (_escape_starts()) {
                        _escape(out);
                    } else {
                        out.push_back(_s[_i++]);
                    }
                }
                return _i > start;
            }

            SGCL_API bool _attribute(CssParsedCompound& out) noexcept;

            // An+B (CSS Syntax 6): odd, even, a number, n with a coefficient
            SGCL_API bool _nth(int& a, int& b) noexcept;

            SGCL_API bool _pseudo(CssParsedCompound& out) noexcept;

            std::string_view _s;
            size_t _i = 0;
            int _depth = 0;
            int _in_has = 0;   // the :has lists open around the reading
            CssCombinator _pending = CssCombinator::descendant;
        };

        //----------------------------------------------------------------
        // matching
        //----------------------------------------------------------------
        using CssNode = HtmlNodeData;

        struct CssMatcher {
            const CssNode* scope;   // the element :scope is, or null for the document's root element

            // The positions of the children of a parent, worked out once for
            // all of them and kept for every parent asked (the walk of a
            // document goes back to a parent after its children's subtrees):
            // the element siblings counted again for every child made
            // :nth-child quadratic in a parent's children (2000 rows of a
            // table, 422 ns an element). Per child index: the position among
            // the elements, among the elements of its type, and how many of
            // its type there are; plain memory of one match or selection
            struct Positions {
                std::vector<int> position, type_position, type_count;
                int elements = 0;
            };
            mutable std::unordered_map<const CssNode*, Positions> _positions_of;
            mutable const CssNode* _parent = nullptr;
            mutable const Positions* _last = nullptr;

            // nth-child(An+B of S): per (parent, S) and child index, how many
            // children up to it (it too) match S
            mutable std::map<std::tuple<uintptr_t, uintptr_t>, std::vector<int>> _of_positions;

            // The walks of the descendant and subsequent combinators, of :lang
            // and of :has remembered per node once the walks of this matcher
            // pass MemoAfter steps and 16 steps for each element the
            // selection visited: what an ancestor (an earlier sibling)
            // matching compounds[0..k] is, asked of every element, was a walk
            // to the root for each, and "p div div" over 10 000 nested divs
            // walked 10^11 times. Below the threshold (the walks of a
            // document of practice, a few ancestors an element) nothing is
            // kept; past it, for the rest of the matcher's life
            static constexpr size_t MemoAfter = 4096;
            static constexpr size_t MemoPerElement = 16;
            mutable size_t _steps = 0;
            // the attribute bytes the class and attribute selectors read: the
            // rest of a check's work, which inline_css counts with the steps
            mutable size_t _bytes = 0;
            mutable size_t _visited = 0;   // the elements the selection asked (css_selector::_walk)
            mutable bool _memo = false;
            using WalkKey = std::tuple<uintptr_t, size_t, uintptr_t, bool>;   // complex, k, anchor, siblings
            // what a walk found at each element: two bits an element by its
            // number in the document (HtmlNodeData::order), known and the
            // answer, in words grown as far as the elements asked (close-txt
            // T5: a hash map of every element passed, 40-48 bytes an entry
            // per walk, was 9.5 KB an element under 200 compounds)
            class Memo {
            public:
                // -1 not known, else the answer
                int get(const CssNode* n) const noexcept {
                    const size_t bit = size_t(n->order) * 2;
                    if (bit / 64 >= _words.size()) {
                        return -1;
                    }
                    const uint64_t w = _words[bit / 64] >> (bit % 64);
                    return (w & 1) ? int(w >> 1 & 1) : -1;
                }

                void put(const CssNode* n, bool value) {
                    const size_t bit = size_t(n->order) * 2;
                    if (bit / 64 >= _words.size()) {
                        _words.resize(std::max(bit / 64 + 1, _words.size() * 2), 0);
                    }
                    _words[bit / 64] |= (uint64_t(1) | uint64_t(value) << 1) << (bit % 64);
                }

            private:
                std::vector<uint64_t> _words;
            };
            mutable std::map<WalkKey, Memo> _walks;
            mutable WalkKey _last_key{};   // the walk asked last: a run of elements asks the same
            mutable Memo* _last_walk = nullptr;
            mutable std::vector<const CssNode*> _chain;   // any_before's nodes, the walks' one stack
            mutable std::unordered_map<const CssNode*, const string*> _langs;
            // :has's answers past the threshold, per complex and element: an
            // answer does not depend on who asks, and many ask the same
            // element (each li of "ul:has(> b) > li" its ul)
            mutable std::map<uintptr_t, Memo> _answers;

            // The net of the match (DESIGN 1625): a compound reached through a
            // combinator, or a selector nested in a pseudo-class, where the
            // stack the thread has left is under the library's reserve
            // (src/core/detail/stack_guard.h) cuts the matcher: that check
            // and every one after it answer false with no deeper call, and
            // the memo of the walks is no longer sound. The callers read it
            // after each element (cut()): css_select_counted answers as past
            // its work bound; select, select_first and matches throw, in
            // their own frame once the matcher came back up (css.cpp). The
            // thread's bounds are read once a matcher, at its first look
            // (_floor the highest address until then, so the first look takes
            // the slow path); _floor is 1 where they are unknown or the frame
            // lies outside them, which never cuts
            mutable bool _cut = false;
            mutable uintptr_t _floor = UINTPTR_MAX;

            bool cut() const noexcept {
                return _cut;
            }

            // Whether the level about to go deeper is cut: true from the
            // first low look on: the stack pointer read and compared with the
            // floor, the rest out of line
            SGCL_INLINE_HOT bool _low() const noexcept {
                if (sgcl::detail::os::stack_pointer() < _floor) [[unlikely]] {
                    return _low_slow();
                }
                return _cut;
            }

            // The selectors nested in a pseudo-class (:is, :where, nth-child of
            // S; :not; :has), each with the net's look first, out of line as
            // the combinator's step is
            SGCL_NOINLINE bool _in_nested(const CssSpan<CssComplex>& list, const CssNode* n) const noexcept {
                return !_low() && in_list(list, n);
            }

            // cut, here or inside: false, as every check after it (never the
            // negation of a cut answer)
            SGCL_NOINLINE bool _not_nested(const CssSpan<CssComplex>& list, const CssNode* n) const noexcept {
                return !_low() && !in_list(list, n) && !_cut;
            }

            SGCL_NOINLINE bool _has_nested(const CssSpan<CssComplex>& list, const CssNode* n) const noexcept {
                if (_low()) {
                    return false;
                }
                for (const CssComplex& c : list) {
                    if (has(c, n)) {
                        return true;
                    }
                }
                return false;
            }

            // The first look (the thread's floor and the library's reserve
            // read), or a frame below the floor: out of line
            SGCL_NOINLINE bool _low_slow() const noexcept {
                if (_floor == UINTPTR_MAX) {
                    const size_t left = sgcl::detail::stack_left();
                    _floor = left == SIZE_MAX ? 1 : sgcl::detail::stack_here() - left + sgcl::detail::StackReserve;
                }
                if (sgcl::detail::stack_here() < _floor) {
                    _cut = true;
                }
                return _cut;
            }

            // Whether the walks are remembered: once past the threshold, for good
            bool memoize() const noexcept {
                if (!_memo && _steps >= MemoAfter && _steps / MemoPerElement >= _visited) {
                    _memo = true;
                }
                return _memo;
            }

            static bool is_element(const CssNode* n) noexcept {
                return n && n->kind == html::KElement;
            }

            static const CssNode* parent_element(const CssNode* n) noexcept {
                const CssNode* p = n->parent.get();
                return is_element(p) ? p : nullptr;
            }

            static const CssNode* previous_element(const CssNode* n) noexcept {
                const CssNode* p = n->parent.get();
                if (!p) {
                    return nullptr;
                }
                for (size_t k = n->index; k-- > 0;) {
                    const CssNode* s = HtmlBuilder::data(p->children[k]);
                    if (is_element(s)) {
                        return s;
                    }
                }
                return nullptr;
            }

            static const CssNode* next_element(const CssNode* n) noexcept {
                const CssNode* p = n->parent.get();
                if (!p) {
                    return nullptr;
                }
                for (size_t k = n->index + 1; k < p->children.size(); ++k) {
                    const CssNode* s = HtmlBuilder::data(p->children[k]);
                    if (is_element(s)) {
                        return s;
                    }
                }
                return nullptr;
            }

            static const string* attribute(const CssNode* n, std::string_view name) noexcept {
                for (const html_attribute& a : n->attrs) {
                    if (a.name.as_string_view() == name) {
                        return &a.value;
                    }
                }
                return nullptr;
            }

            static bool equal_ascii_fold(std::string_view a, std::string_view b) noexcept {
                if (a.size() != b.size()) {
                    return false;
                }
                for (size_t i = 0; i < a.size(); ++i) {
                    char x = a[i], y = b[i];
                    x = x >= 'A' && x <= 'Z' ? char(x + 32) : x;
                    y = y >= 'A' && y <= 'Z' ? char(y + 32) : y;
                    if (x != y) {
                        return false;
                    }
                }
                return true;
            }

            // The attributes whose values HTML compares without ASCII case in
            // a selector (HTML 4.16.2, the list of the HTML elements' attributes)
            static bool blind_value(std::string_view name) noexcept {
                static constexpr const char* Names[] = {
                    "accept", "accept-charset", "align", "alink", "axis", "bgcolor", "charset", "checked", "clear",
                    "codetype", "color", "compact", "declare", "defer", "dir", "direction", "disabled", "enctype",
                    "face", "frame", "hreflang", "http-equiv", "lang", "language", "link", "media", "method",
                    "multiple", "nohref", "noresize", "noshade", "nowrap", "readonly", "rel", "rev", "rules", "scope",
                    "scrolling", "selected", "shape", "target", "text", "type", "valign", "valuetype", "vlink",
                };
                for (const char* n : Names) {
                    if (name == n) {
                        return true;
                    }
                }
                return false;
            }

            static bool white(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
            }

            // Whether `want` (longer than 16 bytes) is in `have`, ASCII case
            // folded when `fold`: Knuth–Morris–Pratt, linear in both; the
            // comparison at each byte was |have|·|want| ("[x*=…]" of 50 KB
            // over an attribute of 100 KB of "aaa…", 2.5·10^9 steps)
            static bool contains(std::string_view have, std::string_view want, bool fold) noexcept {
                auto low = [fold](char c) { return fold && c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
                std::vector<size_t> border(want.size(), 0);   // of want[0..i]: the longest proper prefix that ends it
                for (size_t i = 1, k = 0; i < want.size(); ++i) {
                    while (k > 0 && low(want[i]) != low(want[k])) {
                        k = border[k - 1];
                    }
                    if (low(want[i]) == low(want[k])) {
                        ++k;
                    }
                    border[i] = k;
                }
                for (size_t i = 0, k = 0; i < have.size(); ++i) {
                    while (k > 0 && low(have[i]) != low(want[k])) {
                        k = border[k - 1];
                    }
                    if (low(have[i]) == low(want[k]) && ++k == want.size()) {
                        return true;
                    }
                }
                return false;
            }

            bool attribute_matches(const CssSimpleSelector& s, const CssNode* n) const noexcept {
                const string* v = attribute(n, s.name);
                if (!v) {
                    return false;
                }
                _bytes += v->size();
                if (s.op == CssAttr::exists) {
                    return true;
                }
                bool fold = s.icase || (!s.scase && n->ns == html::NsHtml && blind_value(s.name));
                std::string_view have = v->as_string_view(), want = s.value;
                auto eq = [&](std::string_view x, std::string_view y) { return fold ? equal_ascii_fold(x, y) : x == y; };
                switch (s.op) {
                case CssAttr::equals:
                    return eq(have, want);
                case CssAttr::includes:
                    if (want.empty()) {
                        return false;
                    }
                    for (size_t i = 0; i < have.size();) {
                        while (i < have.size() && white(have[i])) {
                            ++i;
                        }
                        size_t j = i;
                        while (j < have.size() && !white(have[j])) {
                            ++j;
                        }
                        if (j > i && eq(have.substr(i, j - i), want)) {
                            return true;
                        }
                        i = j;
                    }
                    return false;
                case CssAttr::dash:
                    return eq(have, want) || (have.size() > want.size() && have[want.size()] == '-'
                                              && eq(have.substr(0, want.size()), want));
                case CssAttr::prefix:
                    return !want.empty() && have.size() >= want.size() && eq(have.substr(0, want.size()), want);
                case CssAttr::suffix:
                    return !want.empty() && have.size() >= want.size() && eq(have.substr(have.size() - want.size()), want);
                case CssAttr::substring:
                    if (want.empty() || have.size() < want.size()) {
                        return false;
                    }
                    if (want.size() <= 16) {
                        for (size_t i = 0; i + want.size() <= have.size(); ++i) {
                            if (eq(have.substr(i, want.size()), want)) {
                                return true;
                            }
                        }
                        return false;
                    }
                    return contains(have, want, fold);
                default:
                    return false;
                }
            }

            static bool same_type(const CssNode* a, const CssNode* b) noexcept {
                return a->ns == b->ns && a->name == b->name;
            }

            static bool nth(int a, int b, int index) noexcept {
                // index = a*n + b for some n >= 0
                if (a == 0) {
                    return index == b;
                }
                int diff = index - b;
                return diff % a == 0 && diff / a >= 0;
            }

            bool in_list(const CssSpan<CssComplex>& list, const CssNode* n) const noexcept {
                for (const CssComplex& c : list) {
                    if (complex(c, n)) {
                        return true;
                    }
                }
                return false;
            }

            // the position (1-based) of n among its element siblings that
            // count, from the start or the end
            static void _positions(const CssNode* p, Positions& out) {
                size_t count = p->children.size();
                out.position.assign(count, 0);
                out.type_position.assign(count, 0);
                out.type_count.assign(count, 0);
                out.elements = 0;
                // a type's slot by its name, per namespace: looked up, not a
                // scan of the types seen (100 000 custom elements <x1/><x2/>…)
                sgcl::detail::KeyIndex slots[3];
                std::vector<int> seen;   // per slot: how many so far
                for (size_t k = 0; k < count; ++k) {
                    const CssNode* c = HtmlBuilder::data(p->children[k]);
                    if (!is_element(c)) {
                        continue;
                    }
                    out.position[k] = ++out.elements;
                    auto slot = slots[c->ns < 3 ? c->ns : 0].insert(c->name.as_string_view(), seen.size());
                    if (slot.inserted) {
                        seen.push_back(0);
                    }
                    out.type_position[k] = ++seen[slot.value];
                    out.type_count[k] = int(slot.value);   // the type's slot until the counts are known
                }
                for (size_t k = 0; k < count; ++k) {
                    if (out.position[k]) {
                        out.type_count[k] = seen[size_t(out.type_count[k])];
                    }
                }
            }

            int position(const CssNode* n, bool from_end, bool of_type, const CssSpan<CssComplex>* of) const noexcept {
                const CssNode* p = n->parent.get();
                if (p && !of) {
                    if (p != _parent) {
                        auto [it, made] = _positions_of.try_emplace(p);
                        if (made) {
                            _positions(p, it->second);
                        }
                        _parent = p;
                        _last = &it->second;
                    }
                    const Positions& at = *_last;
                    size_t k = n->index;
                    if (of_type) {
                        return from_end ? at.type_count[k] - at.type_position[k] + 1 : at.type_position[k];
                    }
                    return from_end ? at.elements - at.position[k] + 1 : at.position[k];
                }
                if (p && !of_type) {
                    // n matches S (the caller asked): the children up to it that do
                    auto key = std::make_tuple(uintptr_t(p), uintptr_t(of));
                    auto it = _of_positions.find(key);
                    if (it == _of_positions.end()) {
                        std::vector<int> counts(p->children.size(), 0);
                        int matching = 0;
                        for (size_t k = 0; k < counts.size(); ++k) {
                            const CssNode* c = HtmlBuilder::data(p->children[k]);
                            if (is_element(c) && in_list(*of, c)) {
                                ++matching;
                            }
                            counts[k] = matching;
                        }
                        it = _of_positions.emplace(key, std::move(counts)).first;   // after: in_list may add others
                    }
                    const std::vector<int>& counts = it->second;
                    int upto = counts[n->index];
                    return from_end ? counts.back() - upto + 1 : upto;
                }
                int k = 1;
                for (const CssNode* s = from_end ? next_element(n) : previous_element(n); s;
                     s = from_end ? next_element(s) : previous_element(s)) {
                    if (of_type ? same_type(s, n) : (!of || in_list(*of, s))) {
                        ++k;
                    }
                }
                return k;
            }

            static bool form_element(const CssNode* n) noexcept {
                if (n->ns != html::NsHtml) {
                    return false;
                }
                std::string_view m = n->name.as_string_view();
                return m == "button" || m == "input" || m == "select" || m == "textarea" || m == "optgroup"
                    || m == "option" || m == "fieldset";
            }

            bool simple(const CssSimpleSelector& s, const CssNode* n) const noexcept {
                switch (s.kind) {
                case CssSimple::universal:
                    return true;
                case CssSimple::type:
                    return n->ns == html::NsHtml ? equal_ascii_fold(n->name.as_string_view(), s.name) : n->name.as_string_view() == s.name;
                case CssSimple::id: {
                    const string* v = attribute(n, "id");
                    return v && v->as_string_view() == s.name;
                }
                case CssSimple::klass: {
                    const string* v = attribute(n, "class");
                    if (!v) {
                        return false;
                    }
                    std::string_view have = v->as_string_view();
                    _bytes += have.size();
                    for (size_t i = 0; i < have.size();) {
                        while (i < have.size() && white(have[i])) {
                            ++i;
                        }
                        size_t j = i;
                        while (j < have.size() && !white(have[j])) {
                            ++j;
                        }
                        if (j > i && have.substr(i, j - i) == s.name) {
                            return true;
                        }
                        i = j;
                    }
                    return false;
                }
                case CssSimple::attribute:
                    return attribute_matches(s, n);
                case CssSimple::root:
                    return !parent_element(n);
                case CssSimple::scope:
                    return scope ? n == scope : !parent_element(n);
                case CssSimple::empty:
                    for (const html_node& c : n->children) {
                        const CssNode* d = HtmlBuilder::data(c);
                        if (d->kind == html::KElement || (d->kind == html::KText && !d->data.empty())) {
                            return false;
                        }
                    }
                    return true;
                case CssSimple::first_child:
                    return !previous_element(n);
                case CssSimple::last_child:
                    return !next_element(n);
                case CssSimple::only_child:
                    return !previous_element(n) && !next_element(n);
                case CssSimple::first_of_type:
                    return position(n, false, true, nullptr) == 1;
                case CssSimple::last_of_type:
                    return position(n, true, true, nullptr) == 1;
                case CssSimple::only_of_type:
                    return position(n, false, true, nullptr) == 1 && position(n, true, true, nullptr) == 1;
                case CssSimple::nth_child:
                case CssSimple::nth_last_child:
                    if (!s.list.empty() && !_in_nested(s.list, n)) {
                        return false;
                    }
                    return nth(s.a, s.b, position(n, s.kind == CssSimple::nth_last_child, false, s.list.empty() ? nullptr : &s.list));
                case CssSimple::nth_of_type:
                    return nth(s.a, s.b, position(n, false, true, nullptr));
                case CssSimple::nth_last_of_type:
                    return nth(s.a, s.b, position(n, true, true, nullptr));
                case CssSimple::not_:
                    return _not_nested(s.list, n);
                case CssSimple::is:
                case CssSimple::where:
                    return _in_nested(s.list, n);
                case CssSimple::has:
                    return _has_nested(s.list, n);
                case CssSimple::any_link: {
                    std::string_view m = n->name.as_string_view();
                    return n->ns == html::NsHtml && (m == "a" || m == "area") && attribute(n, "href");
                }
                case CssSimple::checked: {
                    std::string_view m = n->name.as_string_view();
                    if (n->ns != html::NsHtml) {
                        return false;
                    }
                    if (m == "option") {
                        return attribute(n, "selected");
                    }
                    if (m == "input") {
                        const string* t = attribute(n, "type");
                        return t && (equal_ascii_fold(t->as_string_view(), "checkbox") || equal_ascii_fold(t->as_string_view(), "radio"))
                            && attribute(n, "checked");
                    }
                    return false;
                }
                case CssSimple::disabled:
                    return form_element(n) && attribute(n, "disabled");
                case CssSimple::enabled:
                    return form_element(n) && !attribute(n, "disabled");
                case CssSimple::required:
                case CssSimple::optional_: {
                    std::string_view m = n->name.as_string_view();
                    bool field = n->ns == html::NsHtml && (m == "input" || m == "select" || m == "textarea");
                    bool req = field && attribute(n, "required");
                    return field && (s.kind == CssSimple::required ? req : !req);
                }
                case CssSimple::read_only:
                case CssSimple::read_write: {
                    std::string_view m = n->name.as_string_view();
                    bool editable = n->ns == html::NsHtml && (m == "input" || m == "textarea") && !attribute(n, "readonly")
                                 && !attribute(n, "disabled");
                    if (const string* ce = attribute(n, "contenteditable"); ce && !equal_ascii_fold(ce->as_string_view(), "false")) {
                        editable = true;
                    }
                    return s.kind == CssSimple::read_write ? editable : !editable;
                }
                case CssSimple::lang:
                    if (const string* l = lang_of(n)) {
                        std::string_view v = l->as_string_view();
                        std::string_view want = s.value;
                        return v.size() >= want.size() && equal_ascii_fold(v.substr(0, want.size()), want)
                            && (v.size() == want.size() || v[want.size()] == '-');
                    }
                    return false;
                case CssSimple::defined:
                    return true;
                case CssSimple::never:
                    return false;
                }
                return false;
            }

            // The lang attribute of n or of its nearest ancestor that has one
            const string* lang_of(const CssNode* n) const noexcept {
                if (!memoize()) {
                    for (const CssNode* e = n; e; e = parent_element(e)) {
                        ++_steps;
                        if (const string* l = attribute(e, "lang")) {
                            return l;
                        }
                    }
                    return nullptr;
                }
                std::vector<const CssNode*> chain;
                const string* found = nullptr;
                for (const CssNode* e = n; e; e = parent_element(e)) {
                    auto it = _langs.find(e);
                    if (it != _langs.end()) {
                        found = it->second;
                        break;
                    }
                    if (const string* l = attribute(e, "lang")) {
                        found = l;
                        _langs.emplace(e, l);
                        break;
                    }
                    chain.push_back(e);
                }
                for (const CssNode* e : chain) {
                    _langs.emplace(e, found);
                }
                return found;
            }

            // Whether an element matching a compound of a relative selector
            // can stand at p: never at the anchor of :has or at its parent,
            // nor above or before them (every compound matches below the
            // anchor, or after it among its siblings and below them)
            static bool outside(const CssNode* p, const CssNode* anchor) noexcept {
                return anchor && (p == anchor || p == anchor->parent.get());
            }

            // Whether an ancestor of n (siblings: an element before n among its
            // siblings) matches compounds[0..k]: g(p) = from(k, p) || g(next(p));
            // under an anchor the walk ends where outside() starts
            bool any_before(const CssComplex& c, size_t k, const CssNode* n, const CssNode* anchor,
                            bool siblings) const noexcept {
                auto next = [siblings, anchor](const CssNode* x) -> const CssNode* {
                    const CssNode* p = siblings ? previous_element(x) : parent_element(x);
                    return p && !outside(p, anchor) ? p : nullptr;
                };
                if (!memoize()) {
                    for (const CssNode* p = next(n); p; p = next(p)) {
                        ++_steps;
                        if (from(c, k, p, anchor)) {
                            return true;
                        }
                    }
                    return false;
                }
                // a node of std::map stays put while the matching below adds others
                const WalkKey key(uintptr_t(&c), k, uintptr_t(anchor), siblings);
                if (!_last_walk || _last_key != key) {
                    _last_walk = &_walks[key];
                    _last_key = key;
                }
                Memo& memo = *_last_walk;
                // the nodes up to the first remembered one, on one stack
                // for every walk (a walk's from() may walk again, above it):
                // a vector of its own a walk was an allocation an element
                // (close-txt T5). Indices, as the walks above may move it.
                const size_t base = _chain.size();
                bool value = false;
                for (const CssNode* p = next(n); p; p = next(p)) {
                    if (int v = memo.get(p); v >= 0) {
                        value = v != 0;
                        break;
                    }
                    _chain.push_back(p);
                }
                for (size_t i = _chain.size(); i-- > base;) {
                    const CssNode* p = _chain[i];
                    value = value || from(c, k, p, anchor);
                    // the memo of this key, found again: a walk above may
                    // have added keys (std::map keeps it where it is)
                    memo.put(p, value);
                }
                _chain.resize(base);
                return value;
            }

            bool compound(const CssCompound& c, const CssNode* n) const noexcept {
                for (const CssSimpleSelector& s : c.simple) {
                    if (!simple(s, n)) {
                        return false;
                    }
                }
                return true;
            }

            // compounds[0..k] with compounds[k] at n; a relative selector's
            // first compound must stand to `anchor` as its leading combinator
            // says. Under an anchor every n asked is
            // below it, or after it among its siblings and below them, or the
            // anchor or its parent (a child or next combinator's step from
            // there), refused at once: a descendant of the anchor is any n
            // asked past that, with no walk up to it (the walk to the root
            // for each element of each subtree made :has cubic)
            bool from(const CssComplex& c, size_t k, const CssNode* n, const CssNode* anchor) const noexcept {
                if (outside(n, anchor) || !compound(c.compounds[k], n)) {
                    return false;
                }
                CssCombinator how = c.combinators[k];
                if (k == 0) {
                    if (!anchor) {
                        return true;
                    }
                    switch (how) {
                    case CssCombinator::child:
                        return parent_element(n) == anchor;
                    case CssCombinator::descendant:
                        return true;
                    case CssCombinator::next:
                        return previous_element(n) == anchor;
                    case CssCombinator::subsequent:
                        return n->parent.get() == anchor->parent.get() && n->index > anchor->index;
                    default:
                        return true;
                    }
                }
                // a child's or a next sibling's step looks at the stack one
                // compound in eight (k a multiple of 8): its frame is the
                // smallest of the match (none optimized, a tail call; about
                // 150 B without optimisation), so seven unlooked steps take
                // about 1 KB below a look, and a selector of a few compounds
                // takes the step as it did without the net
                if (how == CssCombinator::child && (k & 7) != 0) {
                    const CssNode* p = parent_element(n);
                    // rules-lint: ok MaxChain (256) levels: a level a compound, k going down by one; the parse refuses a selector whose chain, the selectors nested in it counted, is longer (CssParser::_chain)
                    return p && from(c, k - 1, p, anchor);
                }
                if (how == CssCombinator::next && (k & 7) != 0) {
                    const CssNode* p = previous_element(n);
                    // rules-lint: ok MaxChain (256) levels: a level a compound, k going down by one; the parse refuses a selector whose chain, the selectors nested in it counted, is longer (CssParser::_chain)
                    return p && from(c, k - 1, p, anchor);
                }
                // rules-lint: ok MaxChain (256) levels: a level a compound, k going down by one in _step; the parse refuses a selector whose chain, the selectors nested in it counted, is longer (CssParser::_chain)
                return _step(c, k, n, anchor, how);
            }

            // The combinator's step of from, out of line (DESIGN 1625): the
            // net's look and the step to the compound on the left, so that
            // the element's own compound compiles as it did without them
            // (inline, with the nested selectors' looks in simple, they took
            // a selection of ".item", which reaches neither, from 165
            // instructions an element to 188; out of line 166, bench_css)
            SGCL_NOINLINE bool _step(const CssComplex& c, size_t k, const CssNode* n, const CssNode* anchor,
                                     CssCombinator how) const noexcept {
                if (_low()) {
                    return false;   // the net: the compounds to the left not asked
                }
                switch (how) {
                case CssCombinator::child: {
                    const CssNode* p = parent_element(n);
                    // rules-lint: ok MaxChain (256) levels: a level a compound, k going down by one; the parse refuses a selector whose chain, the selectors nested in it counted, is longer (CssParser::_chain)
                    return p && from(c, k - 1, p, anchor);
                }
                case CssCombinator::descendant:
                    return any_before(c, k - 1, n, anchor, false);
                case CssCombinator::next: {
                    const CssNode* p = previous_element(n);
                    // rules-lint: ok MaxChain (256) levels: a level a compound, k going down by one; the parse refuses a selector whose chain, the selectors nested in it counted, is longer (CssParser::_chain)
                    return p && from(c, k - 1, p, anchor);
                }
                case CssCombinator::subsequent:
                    return any_before(c, k - 1, n, anchor, true);
                default:
                    return false;
                }
            }

            bool complex(const CssComplex& c, const CssNode* n) const noexcept {
                return from(c, c.compounds.size() - 1, n, nullptr);
            }

            // :has(c) at n: an element in the place c's leading combinator
            // says — below n, or after it among its siblings and below them.
            // The walks remembered for n as the anchor serve this call only:
            // dropped after it, or they would add up to the elements times
            // their subtrees
            bool has(const CssComplex& c, const CssNode* n) const noexcept {
                if (memoize()) {
                    const Memo& known = _answers[uintptr_t(&c)];
                    if (int v = known.get(n); v >= 0) {
                        return v != 0;
                    }
                }
                bool found = _has(c, n);
                if (!_walks.empty()) {
                    for (auto it = _walks.lower_bound(WalkKey(uintptr_t(&c), 0, 0, false));
                         it != _walks.end() && std::get<0>(it->first) == uintptr_t(&c);) {
                        if (std::get<2>(it->first) == uintptr_t(n)) {
                            it = _walks.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    _last_walk = nullptr;
                }
                if (memoize()) {
                    _answers[uintptr_t(&c)].put(n, found);   // :has is never inside :has: nothing added since
                }
                return found;
            }

            bool _has(const CssComplex& c, const CssNode* n) const noexcept {
                CssCombinator lead = c.combinators[0];
                // where the last compound can stand, from the first level (n's
                // children, or the elements after n among its siblings): at
                // any depth below it once a descendant combinator leads there,
                // else exactly as many levels down as there are child
                // combinators; past the element after n only when a next or
                // subsequent combinator comes before any step down
                bool any_depth = lead == CssCombinator::descendant;
                size_t levels = 0;
                bool wide = lead != CssCombinator::next;
                for (size_t k = 1; k < c.combinators.size(); ++k) {
                    CssCombinator how = c.combinators[k];
                    if (how == CssCombinator::descendant) {
                        any_depth = true;
                    } else if (how == CssCombinator::child) {
                        ++levels;
                    } else if (!any_depth && levels == 0) {
                        wide = true;
                    }
                }
                if (c.compounds.size() == 1 && (lead == CssCombinator::descendant || lead == CssCombinator::subsequent)
                    && memoize()) {
                    return _has_one(c, n, lead == CssCombinator::descendant);
                }
                struct Step {
                    const CssNode* node;
                    size_t level;   // 0: the first level
                };
                std::vector<Step> stack;
                if (lead == CssCombinator::descendant || lead == CssCombinator::child) {
                    for (size_t k = n->children.size(); k-- > 0;) {
                        stack.push_back({HtmlBuilder::data(n->children[k]), 0});
                    }
                } else if (!wide) {
                    if (const CssNode* e = next_element(n)) {
                        stack.push_back({e, 0});
                    }
                } else {
                    const CssNode* p = n->parent.get();
                    if (!p) {
                        return false;
                    }
                    for (size_t k = p->children.size(); k-- > n->index + 1;) {
                        stack.push_back({HtmlBuilder::data(p->children[k]), 0});
                    }
                }
                size_t last = c.compounds.size() - 1;
                while (!stack.empty()) {
                    const Step d = stack.back();
                    stack.pop_back();
                    if (d.node->kind != html::KElement) {
                        continue;
                    }
                    ++_steps;
                    if ((any_depth || d.level == levels) && from(c, last, d.node, n)) {
                        return true;
                    }
                    if (any_depth || d.level < levels) {
                        for (size_t k = d.node->children.size(); k-- > 0;) {
                            stack.push_back({HtmlBuilder::data(d.node->children[k]), d.level + 1});
                        }
                    }
                }
                return false;
            }

            // :has(x) (`below`) and :has(~ x) of one compound x past the
            // threshold: whether a descendant (a later sibling) of n matches
            // x, kept in _answers for every element the walk passes. Each
            // element's answer is worked out once, from its children's (its
            // next sibling's), so a selection asks each element of the
            // document a bounded number of times, not once for each ancestor
            // (each earlier sibling)
            bool _has_one(const CssComplex& c, const CssNode* n, bool below) const noexcept {
                Memo& memo = _answers[uintptr_t(&c)];   // only has(c) adds to it: :has is never inside :has
                const CssCompound& x = c.compounds[0];
                if (int v = memo.get(n); v >= 0) {
                    return v != 0;
                }
                if (!below) {
                    // n and the siblings after it that do not match, up to the
                    // first that matches or is remembered: all one answer
                    std::vector<const CssNode*> chain{n};
                    bool value = false;
                    for (const CssNode* e = next_element(n); e; e = next_element(e)) {
                        if (compound(x, e)) {
                            value = true;
                            break;
                        }
                        if (int v = memo.get(e); v >= 0) {
                            value = v != 0;
                            break;
                        }
                        chain.push_back(e);
                    }
                    for (const CssNode* e : chain) {
                        memo.put(e, value);
                    }
                    return value;
                }
                // after the children of an element, its answer; a child that
                // matches answers for its parent without its subtree
                struct Frame {
                    const CssNode* node;
                    size_t next;
                    bool any;
                };
                std::vector<Frame> stack{{n, 0, false}};
                bool value = false;
                while (!stack.empty()) {
                    Frame& f = stack.back();
                    if (!f.any && f.next < f.node->children.size()) {
                        const CssNode* e = HtmlBuilder::data(f.node->children[f.next++]);
                        if (e->kind != html::KElement) {
                            continue;
                        }
                        if (compound(x, e)) {
                            f.any = true;
                        } else if (int v = memo.get(e); v >= 0) {
                            f.any = v != 0;
                        } else {
                            stack.push_back({e, 0, false});   // f is not used past this
                        }
                        continue;
                    }
                    value = f.any;
                    memo.put(f.node, value);
                    stack.pop_back();
                    if (!stack.empty()) {
                        stack.back().any = stack.back().any || value;
                    }
                }
                return value;
            }
        };

        // The selector of the text; `kept`, where given, is the text as the
        // string the selector keeps for text() (css_selector::parse: the
        // caller's object, shared). Without it the selector keeps no text:
        // one compiled for a call and dropped (html_node::select, inline_css)
        SGCL_API expected<tracked_ptr<const CssSelectorData>, selector_error> css_compile(std::string_view text,
                                                                                          const string* kept = nullptr) noexcept;

        struct CssAccess {
            SGCL_INLINE_HOT static css_selector make(const tracked_ptr<const CssSelectorData>& d) noexcept {
                return css_selector(d);
            }
        };

        // A selector's specificity (css_selector::specificity)
        uint32_t css_specificity(const CssSelectorData& d, size_t i) noexcept;

        // The elements under scope a selector matches, in document order, as
        // css_selector::select finds them, its work counted into `work`: an
        // element visited one and its attributes one each, the matcher's
        // steps (the walks of combinators, :has, :lang) one each and the
        // attribute bytes read one a 16. False once work passes `most`,
        // checked after each element (out then holds what was found)
        bool css_select_counted(const CssSelectorData& d, const HtmlNodeData* scope,
                                std::vector<const HtmlNodeData*>& out, size_t& work, size_t most);

        // Whether a pseudo-class, its name in lower case, is one a user or a
        // browser decides (:hover, :visited, :invalid, ...): read as
        // matching nothing in a document read from text (CssSimple::never)
        bool css_user_state(std::string_view name) noexcept;

        struct CssSelectorData {
            CssSpan<CssComplex> list;          // in block
            dynamic_array<uint64_t> block;     // the tree, its names and values (words: aligned for its pointers)
            string text;

            CssSelectorData() noexcept = default;
            // a copy's runs would point into the block it was copied from
            CssSelectorData(const CssSelectorData&) = delete;
            CssSelectorData& operator=(const CssSelectorData&) = delete;
        };
    }
}
