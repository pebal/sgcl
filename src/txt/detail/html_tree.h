//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/work_budget.h>
#include <src/txt/detail/html_tokenizer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The tree construction of the WHATWG HTML standard (13.2.6), written from its
// insertion modes: the stack of open elements, the list of active formatting
// elements with its Noah's Ark clause, the adoption agency, foster parenting,
// the template insertion modes, foreign content (SVG, MathML) with its
// integration points and adjustments, the quirks modes of the DOCTYPE, and
// the fragment case. The tree is built in an arena of nodes linked by index,
// which html.h then turns into the immutable nodes of a document.
namespace sgcl::inline v1::txt::detail::html {
    enum Ns : uint8_t { NsHtml, NsSvg, NsMath };
    enum Kind : uint8_t { KDocument, KDoctype, KElement, KText, KComment, KFragment };

    // An element's name, interned in its tree: one copy of each distinct
    // name, a word in each node (close-txt T3: a std::string a node was 24
    // bytes and a heap block for a long name). Compares and converts as the
    // string it names.
    class Name {
    public:
        using Entry = std::pair<const std::string, uint32_t>;   // the name and its id in the tree

        Name() noexcept
        : _e(&_empty()) {
        }

        explicit Name(const Entry* e) noexcept
        : _e(e) {
        }

        operator const std::string&() const noexcept {
            return _e->first;
        }

        operator std::string_view() const noexcept {
            return _e->first;
        }

        const std::string& str() const noexcept {
            return _e->first;
        }

        // its place in the tree's table (Names::size()), UINT32_MAX for no name
        uint32_t id() const noexcept {
            return _e->second;
        }

        size_t size() const noexcept {
            return _e->first.size();
        }

        bool empty() const noexcept {
            return _e->first.empty();
        }

        char operator[](size_t k) const noexcept {
            return _e->first[k];
        }

        friend bool operator==(const Name& a, std::string_view b) noexcept {
            return std::string_view(a._e->first) == b;
        }

        friend bool operator==(const Name& a, const Name& b) noexcept {
            return a._e == b._e || a._e->first == b._e->first;
        }

    private:
        const Entry* _e;

        static const Entry& _empty() noexcept {
            static const Entry e{std::string(), UINT32_MAX};
            return e;
        }
    };

    // The names of a tree's elements, each once; a name's entry stays where
    // it is while the table grows and when the tree moves
    class Names {
    public:
        Names() = default;
        Names(Names&&) = default;
        Names& operator=(Names&&) = default;
        Names(const Names&) = delete;
        Names& operator=(const Names&) = delete;

        Name intern(std::string_view s) {
            auto it = _map.find(s);
            if (it == _map.end()) {
                it = _map.emplace(std::string(s), uint32_t(_map.size())).first;
            }
            return Name(&*it);
        }

        size_t size() const noexcept {
            return _map.size();
        }

    private:
        // the names, which the document chooses, under the keyed hash
        std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> _map;
    };

    struct Node {
        uint8_t kind = KElement;
        uint8_t ns = NsHtml;
        int8_t html_ip = -1;           // whether it is an HTML integration point; -1 not yet asked
        int open = 0;                  // the times it stands on the stack of open elements
        Name name;
        std::vector<Attr> attrs;
        std::string data;              // text, comment; DOCTYPE name
        int parent = -1, first = -1, last = -1, next = -1, prev = -1;
        int content = -1;              // a template's contents
        int at = -1;                   // its topmost place on that stack, -1 when it is not there
        int listed = 0;                // the times it stands in the list of active formatting elements
    };

    struct Tree {
        std::vector<Node> nodes;
        Names names;
        int document = 0;
        bool quirks = false, limited_quirks = false;
        std::vector<ParseError> errors;
        int fragment_root = -1;        // the fragment case: the html element whose children are the fragment
        std::string doctype_public, doctype_system;   // the DOCTYPE's ids (a tree has one DOCTYPE at the most)
    };

    inline bool one_of(std::string_view n, std::initializer_list<std::string_view> list) noexcept {
        for (std::string_view x : list) {
            if (n == x) {
                return true;
            }
        }
        return false;
    }

    // ---- element categories ----
    inline bool special_element(const Node& e) noexcept {
        if (e.ns == NsHtml) {
            return one_of(e.name, {"address", "applet", "area", "article", "aside", "base", "basefont", "bgsound",
                "blockquote", "body", "br", "button", "caption", "center", "col", "colgroup", "dd", "details", "dir",
                "div", "dl", "dt", "embed", "fieldset", "figcaption", "figure", "footer", "form", "frame",
                "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hgroup", "hr", "html", "iframe",
                "img", "input", "keygen", "li", "link", "listing", "main", "marquee", "menu", "meta", "nav",
                "noembed", "noframes", "noscript", "object", "ol", "p", "param", "plaintext", "pre", "script",
                "search", "section", "select", "source", "style", "summary", "table", "tbody", "td", "template",
                "textarea", "tfoot", "th", "thead", "title", "tr", "track", "ul", "wbr", "xmp"});
        }
        if (e.ns == NsMath) {
            return one_of(e.name, {"mi", "mo", "mn", "ms", "mtext", "annotation-xml"});
        }
        return one_of(e.name, {"foreignObject", "desc", "title"});
    }

    // the scope boundaries (13.2.4.2): kind 0 default, 1 list item, 2 button, 3 table, 4 select
    inline bool scope_boundary_element(const Node& e, int kind) noexcept {
        if (kind == 3) {   // table scope
            return e.ns == NsHtml && one_of(e.name, {"html", "table", "template"});
        }
        if (kind == 4) {   // select scope: everything but optgroup and option
            return !(e.ns == NsHtml && one_of(e.name, {"optgroup", "option"}));
        }
        bool base = (e.ns == NsHtml && one_of(e.name, {"applet", "caption", "html", "table", "td", "th",
                                                       "marquee", "object", "template"}))
            || (e.ns == NsMath && one_of(e.name, {"mi", "mo", "mn", "ms", "mtext", "annotation-xml"}))
            || (e.ns == NsSvg && one_of(e.name, {"foreignObject", "desc", "title"}));
        if (base) {
            return true;
        }
        if (kind == 1) {   // list item scope
            return e.ns == NsHtml && one_of(e.name, {"ol", "ul"});
        }
        if (kind == 2) {   // button scope
            return e.ns == NsHtml && e.name == "button";
        }
        return false;
    }

    // The stack of open elements, indexed so that what the tree construction
    // asks of it costs no walk: the topmost open element of a name, and for
    // each place the nearest element at or below it of each category the
    // walks stopped at (the scope boundaries, the special elements, the HTML
    // elements, those that reset the insertion mode). A deep document (a
    // hundred thousand nested elements and as many end tags) walked the
    // stack for every token: quadratic. A change in the middle (the
    // adoption agency's) takes the entries above it off and puts them back,
    // as long as the part above it; the tree builder budgets that.
    class OpenStack {
    public:
        enum Category : int {
            CatScope = 0,          // 0..4: the scope boundaries of kind 0..4
            CatSpecial = 5,
            CatSpecialNotAdp = 6,  // special, but address, div and p (the walk of li, dd and dt)
            CatHtml = 7,
            CatMode = 8,           // an HTML element that decides the insertion mode when reset
            Categories = 9,
        };

        struct Entry {
            int node = -1;
            uint32_t key = 0;        // the id of its name: an HTML element's name, another's lowercased
            uint16_t flags = 0;      // its categories
            int prev_same = -1;      // the place of the entry below of the same key
            int prev_at = -1;        // the node's place before this entry
            int below[Categories] = {};   // per category: the nearest place at or below holding one, -1
        };

        explicit OpenStack(Tree& t) noexcept
        : _t(t) {
        }

        void push_back(int i) {
            _push(make(i));
        }

        void pop_back() noexcept {
            const Entry& e = _v.back();
            Node& x = _t.nodes[size_t(e.node)];
            _top[e.key] = e.prev_same;
            x.at = e.prev_at;
            --x.open;
            _v.pop_back();
        }

        void erase_at(size_t k) {
            edit_from(k, [](std::vector<Entry>& above) {
                above.erase(above.begin());
            });
        }

        SGCL_API void insert_at(size_t k, int i);

        SGCL_API void set(size_t k, int i);

        // The entries from place k up taken off (`above`, the lowest first),
        // given to edit, which may erase, insert (an entry of make()) or
        // replace any of them, and put back: one pass for any number of
        // changes. Nothing may ask the stack while edit runs.
        template<class F>
        void edit_from(size_t k, F&& edit) {
            _above.clear();
            _shifted += _v.size() - k;
            while (_v.size() > k) {
                _above.push_back(_v.back());
                pop_back();
            }
            std::reverse(_above.begin(), _above.end());
            edit(_above);
            for (const Entry& e : _above) {
                _push(e);
            }
            _above.clear();
        }

        // An entry for the node, to push or to insert by edit_from
        Entry make(int i) {
            const Node& x = _t.nodes[size_t(i)];
            Entry e;
            e.node = i;
            e.key = _intern(x);
            e.flags = x.ns == NsHtml ? _html_flags[e.key] : _flags(x);   // an HTML element's by its name, once
            return e;
        }

        int back() const noexcept {
            return _v.back().node;
        }

        bool empty() const noexcept {
            return _v.empty();
        }

        size_t size() const noexcept {
            return _v.size();
        }

        int operator[](size_t k) const noexcept {
            return _v[k].node;
        }

        // The place of the topmost open HTML element of the name, -1
        int top(std::string_view name) const noexcept {
            auto it = _html_ids.find(name);
            return it == _html_ids.end() ? -1 : _top[it->second];
        }

        // The place of the topmost open element of another namespace whose
        // lowercased name is `lower`, -1
        int top_foreign(std::string_view lower) const noexcept {
            auto it = _foreign_ids.find(lower);
            return it == _foreign_ids.end() ? -1 : _top[it->second];
        }

        // The nearest place at or below k holding an element of the category, -1
        int below(size_t k, int category) const noexcept {
            return k < _v.size() ? _v[k].below[category] : -1;
        }

        // Whether the entry at place k is of the category
        bool is(size_t k, int category) const noexcept {
            return (_v[k].flags >> category & 1) != 0;
        }

        // The same from the top of the stack
        int top_of(int category) const noexcept {
            return _v.empty() ? -1 : _v.back().below[category];
        }

        // The entries taken off and put back by changes in the middle, in all
        size_t shifted() const noexcept {
            return _shifted;
        }

    private:
        Tree& _t;
        std::vector<Entry> _v;
        std::vector<Entry> _above;   // edit_from's
        std::vector<int> _top;       // per key: the place of its topmost entry, -1
        std::vector<uint16_t> _html_flags;   // per key: an HTML element's categories (0 for the others)
        // the names, which the document chooses, under the keyed hash
        std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> _html_ids, _foreign_ids;
        size_t _shifted = 0;

        uint32_t _intern(const Node& x) {
            if (x.ns == NsHtml) {
                auto it = _html_ids.find(std::string_view(x.name));
                if (it != _html_ids.end()) {
                    return it->second;
                }
                uint32_t id = uint32_t(_top.size());
                _top.push_back(-1);
                _html_flags.push_back(_flags(x));
                _html_ids.emplace(x.name, id);
                return id;
            }
            std::string lower(x.name);
            for (char& c : lower) {
                c = ascii_lower(c);
            }
            auto it = _foreign_ids.find(std::string_view(lower));
            if (it != _foreign_ids.end()) {
                return it->second;
            }
            uint32_t id = uint32_t(_top.size());
            _top.push_back(-1);
            _html_flags.push_back(0);
            _foreign_ids.emplace(std::move(lower), id);
            return id;
        }

        static uint16_t _flags(const Node& x) noexcept {
            uint16_t f = 0;
            for (int kind = 0; kind < 5; ++kind) {
                if (scope_boundary_element(x, kind)) {
                    f |= uint16_t(1u << (CatScope + kind));
                }
            }
            const bool html = x.kind == KElement && x.ns == NsHtml;
            if (special_element(x)) {
                f |= uint16_t(1u << CatSpecial);
                if (!(html && one_of(x.name, {"address", "div", "p"}))) {
                    f |= uint16_t(1u << CatSpecialNotAdp);
                }
            }
            if (html) {
                f |= uint16_t(1u << CatHtml);
                if (one_of(x.name, {"select", "td", "th", "tr", "tbody", "thead", "tfoot", "caption", "colgroup",
                                    "table", "template", "head", "body", "frameset", "html"})) {
                    f |= uint16_t(1u << CatMode);
                }
            }
            return f;
        }

        SGCL_API void _push(Entry e);
    };

    enum Mode : uint8_t {
        MInitial, MBeforeHtml, MBeforeHead, MInHead, MInHeadNoscript, MAfterHead, MInBody, MText, MInTable,
        MInTableText, MInCaption, MInColumnGroup, MInTableBody, MInRow, MInCell, MInSelect, MInSelectInTable,
        MInTemplate, MAfterBody, MInFrameset, MAfterFrameset, MAfterAfterBody, MAfterAfterFrameset,
    };

    class TreeBuilder {
    public:
        SGCL_API TreeBuilder(std::string_view input, bool scripting, bool collect_errors);

        // The whole document
        Tree parse() {
            run();
            return std::move(_tree);
        }

        // The fragment case (13.4): children of a context element of this name
        SGCL_API Tree parse_fragment(std::string_view context, uint8_t context_ns = NsHtml);

    private:
        Tree _tree;
        Tokenizer _tok;
        bool _scripting;
        bool _collect;
        uint8_t _mode = MInitial;
        uint8_t _original = MInitial;
        OpenStack _open{_tree};
        // the list of active formatting elements: each element (-1: a
        // marker) with the token it was made for and its attributes' signature
        struct Formatting {
            int e;
            Token token;
            uint64_t sig;
            uint64_t cost;   // what making its element again spends of _remake: the bytes it holds (remake_cost)
        };
        static constexpr uint64_t RemadeBytesPerByte = 16;          // _remake: the bytes made again a byte of text
        static constexpr uint64_t RemadeBytesFloor = uint64_t(64) << 10;
        std::vector<Formatting> _formatting;
        static constexpr size_t MaxFormatting = 64;   // entries after the last marker (push_formatting)
        sgcl::detail::WorkBudget _remake{0};           // the bytes of the elements made again (reconstruct, adoption), set by the constructor
        size_t _shift_budget = 0;                     // the adoption agency's, set by the constructor
        std::vector<uint8_t> _template_modes;
        int _head = -1, _form = -1;
        int _context = -1;
        bool _frameset_ok = true;
        bool _foster = false;
        bool _skip_lf = false;
        bool _stopped = false;
        bool _eof_again = false;   // in template's end of file: run() dispatches it again
        std::string _pending;                  // in table text
        bool _pending_nonws = false;
        Token _t;                              // the token being processed

        // ---- the arena ----
        int new_node(uint8_t kind) {
            _tree.nodes.push_back(Node());
            _tree.nodes.back().kind = kind;
            return int(_tree.nodes.size() - 1);
        }

        Node& n(int i) noexcept {
            return _tree.nodes[size_t(i)];
        }

        void append(int parent, int child) {
            Node& c = n(child);
            c.parent = parent;
            c.next = -1;
            c.prev = n(parent).last;
            if (c.prev >= 0) {
                n(c.prev).next = child;
            } else {
                n(parent).first = child;
            }
            n(parent).last = child;
        }

        SGCL_API void insert_before(int parent, int child, int ref);

        SGCL_API void detach(int child);

        bool is(int i, std::string_view name, uint8_t ns = NsHtml) noexcept {
            return i >= 0 && n(i).kind == KElement && n(i).ns == ns && n(i).name == name;
        }

        bool is_html(int i) noexcept {
            return i >= 0 && n(i).kind == KElement && n(i).ns == NsHtml;
        }

        int current() noexcept {
            return _open.empty() ? -1 : _open.back();
        }

        SGCL_API int adjusted_current() noexcept;

        void error(const char* code) {
            if (_collect) {
                _tree.errors.push_back(ParseError{_t.offset, code});
            }
        }

        // ---- element categories ----
        static bool formatting(std::string_view name) noexcept {
            return one_of(name, {"a", "b", "big", "code", "em", "font", "i", "nobr", "s", "small", "strike", "strong",
                                 "tt", "u"});
        }

        // 0 default, 1 list item, 2 button, 3 table, 4 select: the topmost
        // HTML element of the name stands above the topmost boundary of the
        // kind (or is it), as the walk from the top finds it
        bool in_scope(std::string_view name, int kind = 0) noexcept {
            int m = _open.top(name);
            return m >= 0 && m >= _open.top_of(OpenStack::CatScope + kind);
        }

        bool node_in_scope(int target) noexcept {
            int at = n(target).at;
            return at >= 0 && at >= _open.top_of(OpenStack::CatScope);
        }

        SGCL_API bool heading_in_scope() noexcept;

        bool in_stack(int i) noexcept {
            return n(i).open > 0;
        }

        bool stack_has(std::string_view name) noexcept {
            return _open.top(name) >= 0;
        }

        SGCL_API void pop_until(std::string_view name);

        SGCL_API void pop_until_heading();

        void remove_from_stack(int target) {
            if (int at = n(target).at; at >= 0) {
                _open.erase_at(size_t(at));
            }
        }

        SGCL_API void generate_implied(std::string_view except = {});

        SGCL_API void generate_implied_thoroughly();

        SGCL_API void close_p();

        // ---- inserting ----
        struct Place {
            int parent;
            int before;   // -1: append
        };

        SGCL_API Place appropriate_place(int override_target = -1);

        // the SVG and MathML names and attributes adjusted (13.2.6.2-4)
        SGCL_API static void adjust_svg_name(std::string& name);

        SGCL_API static void adjust_svg_attrs(std::vector<Attr>& attrs);

        SGCL_API static void adjust_math_attrs(std::vector<Attr>& attrs);

        SGCL_API int create_element(const Token& t, uint8_t ns);

        SGCL_API int insert_element(const Token& t, uint8_t ns = NsHtml);

        SGCL_API int insert_foreign(Token t, uint8_t ns);

        SGCL_API void insert_text(std::string_view data);

        SGCL_API void insert_comment(const Token& t, int parent = -1);

        SGCL_API void insert_generic(const Token& t, uint8_t tok_state);

        // ---- the list of active formatting elements ----
        // What making an element of the token again costs
        SGCL_API static uint64_t remake_cost(const std::vector<Attr>& attrs) noexcept;

        // An order-blind hash of a token's attributes under the keyed hash:
        // the Noah's Ark clause compares the attributes of an element with
        // those of the elements in the list only when this agrees
        SGCL_API static uint64_t attr_signature(const std::vector<Attr>& attrs) noexcept;

        // The same attributes, in any order (a tag's names are distinct)
        SGCL_API static bool same_attributes(const std::vector<Attr>& x, const std::vector<Attr>& y);

        SGCL_API void fmt_erase(size_t k);

        void fmt_set(size_t k, int e) noexcept {
            --n(_formatting[k].e).listed;
            ++n(e).listed;
            _formatting[k].e = e;
        }

        SGCL_API void push_formatting(int e, const Token& t);

        void push_marker() {
            _formatting.push_back(Formatting{-1, Token(), 0, 0});
        }

        SGCL_API void clear_to_marker();

        SGCL_API int formatting_index(int e) noexcept;

        SGCL_API void reconstruct_formatting();

        // ---- the adoption agency (13.2.6.4.7) ----
        // false: act as any other end tag
        SGCL_API bool adoption_agency(const std::string& subject);

        // ---- reset the insertion mode appropriately (13.2.4.1) ----
        // The walk from the top passes every element but the HTML ones of the
        // names that decide (CatMode) and stops at the first of them or at the
        // bottom: the topmost of them, found at once, or the bottom entry
        SGCL_API void reset_mode() noexcept;

        // The mode the entry at place k decides (the bottom one, k == 0,
        // decides whatever it is)
        SGCL_API void mode_at(size_t k) noexcept;

        // ---- the main loop ----
        SGCL_API void run();

        // the class of the current character token
        bool ws_chars() const noexcept {
            return !_t.data.empty() && html_ws(_t.data[0]);
        }

        bool nul_chars() const noexcept {
            return !_t.data.empty() && _t.data[0] == '\0';
        }

        bool start(std::string_view name) const noexcept {
            return _t.type == TkStartTag && _t.name == name;
        }

        bool end(std::string_view name) const noexcept {
            return _t.type == TkEndTag && _t.name == name;
        }

        bool start_of(std::initializer_list<std::string_view> l) const noexcept {
            return _t.type == TkStartTag && one_of(_t.name, l);
        }

        bool end_of(std::initializer_list<std::string_view> l) const noexcept {
            return _t.type == TkEndTag && one_of(_t.name, l);
        }

        bool mathml_text_ip(int i) noexcept {
            return i >= 0 && n(i).ns == NsMath && one_of(n(i).name, {"mi", "mo", "mn", "ms", "mtext"});
        }

        SGCL_API bool html_ip(int i) noexcept;

        SGCL_API void dispatch();

        SGCL_API void process(uint8_t mode);

        void reprocess(uint8_t mode) {
            _mode = mode;
            dispatch();
        }

        // ---- 13.2.6.4.1 initial ----
        SGCL_API static bool starts_with_ci(std::string_view s, std::string_view p) noexcept;

        static bool equals_ci(std::string_view s, std::string_view p) noexcept {
            return s.size() == p.size() && starts_with_ci(s, p);
        }

        SGCL_API void doctype_modes(const Token& t);

        SGCL_API void initial();

        // ---- 13.2.6.4.2 before html ----
        SGCL_API void before_html();

        // ---- 13.2.6.4.3 before head ----
        SGCL_API void before_head();

        // ---- 13.2.6.4.4 in head ----
        SGCL_API void in_head();

        // ---- 13.2.6.4.5 in head noscript ----
        SGCL_API void in_head_noscript();

        // ---- 13.2.6.4.6 after head ----
        SGCL_API void after_head();

        // ---- 13.2.6.4.7 in body ----
        // The token's attributes the element lacks added to it (a second
        // <html> or <body>): looked up, not a scan of the element's for each
        SGCL_API void merge_attributes(int target);

        // The walk from the top to the first HTML element of the name, which
        // a special element stops: the topmost of the name against the
        // topmost special element
        SGCL_API void any_other_end_tag();

        SGCL_API void in_body();

        // ---- 13.2.6.4.8 text ----
        SGCL_API void text_mode();

        // ---- 13.2.6.4.9 in table ----
        SGCL_API void clear_to_table_context(std::initializer_list<std::string_view> names);

        SGCL_API void in_table();

        // ---- 13.2.6.4.10 in table text ----
        SGCL_API void in_table_text();

        // ---- 13.2.6.4.11 in caption ----
        SGCL_API void in_caption();

        // ---- 13.2.6.4.12 in column group ----
        SGCL_API void in_column_group();

        // ---- 13.2.6.4.13 in table body ----
        SGCL_API void in_table_body();

        // ---- 13.2.6.4.14 in row ----
        SGCL_API void in_row();

        // ---- 13.2.6.4.15 in cell ----
        SGCL_API void close_cell();

        SGCL_API void in_cell();

        // ---- 13.2.6.4.16 in select ----
        SGCL_API void in_select();

        // ---- 13.2.6.4.17 in select in table ----
        SGCL_API void in_select_in_table();

        // ---- 13.2.6.4.18 in template ----
        SGCL_API void in_template();

        // ---- 13.2.6.4.19 after body ----
        SGCL_API void after_body();

        // ---- 13.2.6.4.20 in frameset ----
        SGCL_API void in_frameset();

        // ---- 13.2.6.4.21 after frameset ----
        SGCL_API void after_frameset();

        // ---- 13.2.6.4.22-23 after after body, after after frameset ----
        SGCL_API void after_after_body();

        SGCL_API void after_after_frameset();

        // ---- 13.2.6.5 foreign content ----
        SGCL_API void foreign();
    };
}
