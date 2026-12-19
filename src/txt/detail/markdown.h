//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/string.h>
#include <sgcl/txt/markdown.h>     // markdown_kind, markdown_options
#include <src/txt/detail/string_out.h>   // StringOut: the HTML straight into its string

// The parser of sgcl/txt/markdown.h: CommonMark 0.31.2 by the strategy of its
// appendix — the blocks of a line by line, each line matched against the
// open blocks and then tried for new ones, the inlines of each leaf by the
// delimiter stack and the bracket stack — and the extensions of GitHub
// Flavored Markdown. The tree is built in an arena of indices.

#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/keyed_hash.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt::detail::md {
    using Kind = markdown_kind;

    // ---- characters ----

    inline bool is_space_tab(char c) noexcept {
        return c == ' ' || c == '\t';
    }

    inline bool is_ascii_punct(char c) noexcept {
        unsigned char u = static_cast<unsigned char>(c);
        return (u >= 0x21 && u <= 0x2F) || (u >= 0x3A && u <= 0x40) || (u >= 0x5B && u <= 0x60) ||
               (u >= 0x7B && u <= 0x7E);
    }

    inline bool is_ascii_alpha(char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    }

    inline bool is_ascii_digit(char c) noexcept {
        return c >= '0' && c <= '9';
    }

    inline bool is_ascii_alnum(char c) noexcept {
        return is_ascii_alpha(c) || is_ascii_digit(c);
    }

    inline char ascii_lower(char c) noexcept {
        return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    }

    // Unicode white space (Zs, tab, line feed, form feed, carriage return)
    SGCL_API bool is_unicode_space(char32_t c) noexcept;

    // Unicode punctuation: the categories P and S (CommonMark 0.31)
    SGCL_API bool is_unicode_punct(char32_t c) noexcept;

    SGCL_API void put_utf8(std::string& out, char32_t c);

    // An entity or a numeric reference at s[i] ('&'): its text appended and
    // its length, or 0 when there is none
    SGCL_API size_t entity(std::string_view s, size_t i, std::string& out);

    // Backslash escapes and entities of a text resolved (a link's
    // destination, title, a code block's info string)
    SGCL_API std::string unescape(std::string_view s);

    // A link label made a key: case folded (Unicode's full folding),
    // white space collapsed to one space and trimmed
    SGCL_API std::string label_key(std::string_view s);

    // ---- the tree ----

    // A node: small, the rare parts aside (a link's destination and title,
    // a code block's info string in Tree::extras; what reading blocks needs
    // in Blocks)
    struct Node {
        Kind k = Kind::document;
        markdown_align align = markdown_align::none;
        int8_t checked = -1;
        bool open = true;
        bool hidden = false;     // a paragraph of only link reference definitions
        bool ordered = false;
        bool tight = true;
        char marker = 0;         // a list's bullet ('.' or ')' if ordered); 1 on a delimiter's text; 'x' on
                                 // an extended www or URL autolink's link
        bool in_chars = false;   // the literal is in Tree::chars, not Tree::raw
        int parent = -1, first = -1, last = -1, prev = -1, next = -1;
        int level = 0;
        int start = 1;
        int extra = -1;          // in Tree::extras
        int state = -1;          // in Blocks::states
        uint32_t lit = 0, lit_len = 0;   // the literal: in Tree::raw (a slice of a leaf's content) or Tree::chars
    };

    struct Extra {
        std::string url, title, info;
    };

    struct Tree {
        std::vector<Node> nodes;
        std::vector<Extra> extras;
        std::string raw;     // the leaves' content while blocks are read, code and raw HTML
        std::string chars;   // the inlines' texts

        std::string_view literal(int n) const noexcept {
            const Node& x = nodes[size_t(n)];
            return std::string_view(x.in_chars ? chars : raw).substr(x.lit, x.lit_len);
        }

        bool in_raw(std::string_view piece) const noexcept {
            return !raw.empty() && piece.data() >= raw.data() && piece.data() + piece.size() <= raw.data() + raw.size();
        }

        // a slice of the raw content, without a copy
        void raw_slice(int n, std::string_view piece) noexcept {
            Node& x = nodes[size_t(n)];
            x.in_chars = false;
            x.lit = uint32_t(piece.data() - raw.data());
            x.lit_len = uint32_t(piece.size());
        }

        // inline text after n's: joined in place when it follows n's in the
        // raw content, else n's text moved to the end of chars and joined there
        void join(int n, std::string_view more) {
            Node& x = nodes[size_t(n)];
            if (!x.in_chars && in_raw(more) && raw.data() + x.lit + x.lit_len == more.data()) {
                x.lit_len += uint32_t(more.size());
                return;
            }
            to_chars_end(n);
            chars.append(more);
            nodes[size_t(n)].lit_len += uint32_t(more.size());
        }

        // n's text made the last of chars
        void to_chars_end(int n) {
            Node& x = nodes[size_t(n)];
            if (x.in_chars && x.lit + x.lit_len == chars.size()) {
                return;
            }
            uint32_t at = uint32_t(chars.size());
            if (x.in_chars) {
                chars.append(chars, x.lit, x.lit_len);
            } else {
                chars.append(raw, x.lit, x.lit_len);
            }
            x.in_chars = true;
            x.lit = at;
        }

        // the pool's text of n made to end the pool, then more appended
        SGCL_API static void grow(std::string& pool, Node& x, std::string_view more);

        void raw_append(int n, std::string_view more) {
            grow(raw, nodes[size_t(n)], more);
        }

        void chars_append(int n, std::string_view more) {
            grow(chars, nodes[size_t(n)], more);
        }

        void chars_set(int n, std::string_view value) {
            Node& x = nodes[size_t(n)];
            x.in_chars = true;
            x.lit = uint32_t(chars.size());
            x.lit_len = uint32_t(value.size());
            chars.append(value);
        }

        SGCL_API void raw_set(int n, std::string_view value);

        // the literal's first and last bytes dropped
        void trim(int n, size_t front, size_t back) noexcept {
            Node& x = nodes[size_t(n)];
            x.lit += uint32_t(front);
            x.lit_len -= uint32_t(front + back);
        }

        SGCL_API Extra& ex(int n);

        std::string_view url(int n) const noexcept {
            int e = nodes[size_t(n)].extra;
            return e < 0 ? std::string_view() : std::string_view(extras[size_t(e)].url);
        }

        std::string_view title(int n) const noexcept {
            int e = nodes[size_t(n)].extra;
            return e < 0 ? std::string_view() : std::string_view(extras[size_t(e)].title);
        }

        std::string_view info(int n) const noexcept {
            int e = nodes[size_t(n)].extra;
            return e < 0 ? std::string_view() : std::string_view(extras[size_t(e)].info);
        }

        int make(Kind k) {
            nodes.emplace_back();
            nodes.back().k = k;
            return int(nodes.size() - 1);
        }

        void append_child(int parent, int c) {
            Node& p = nodes[size_t(parent)];
            Node& n = nodes[size_t(c)];
            n.parent = parent;
            n.prev = p.last;
            n.next = -1;
            if (p.last >= 0) {
                nodes[size_t(p.last)].next = c;
            } else {
                p.first = c;
            }
            nodes[size_t(parent)].last = c;
        }

        SGCL_API void unlink(int c);

        SGCL_API void insert_after(int ref, int c);

        Node& operator[](int i) {
            return nodes[size_t(i)];
        }
    };

    struct Reference {
        std::string url, title;
    };

    // The definitions by their normalized labels, which the text chooses:
    // under the per-process keyed hash, so that no text fills one bucket
    using References = std::unordered_map<std::string, Reference, sgcl::detail::KeyedHash, std::equal_to<>>;

    // ---- link pieces, shared by the definitions and the inline links ----

    // A link destination at s[i]: its unescaped text and the end, or npos
    SGCL_API size_t scan_destination(std::string_view s, size_t i, std::string& out);

    // A link title at s[i]: "…", '…' or (…), its unescaped text and the end, or npos
    SGCL_API size_t scan_title(std::string_view s, size_t i, std::string& out);

    // A link label at s[i] ('['): the end past ']', or npos; at most 999
    // characters, no unescaped bracket, not only white space
    SGCL_API size_t scan_label(std::string_view s, size_t i);

    // white space with at most one line ending
    SGCL_API size_t skip_space_one_newline(std::string_view s, size_t i, bool& newline);

    // The link reference definitions at the start of a paragraph's content
    // taken out of it into refs (the first of a label wins); the bytes they
    // took
    SGCL_API size_t take_definitions(std::string_view s, References& refs);

    // ---- blocks ----

    SGCL_API bool can_contain(Kind parent, Kind child) noexcept;

    // The tag names of an HTML block of type 6
    SGCL_API bool block_tag(std::string_view name) noexcept;

    SGCL_API bool starts_with_ci(std::string_view s, size_t i, std::string_view p) noexcept;

    // ---- raw HTML (6.6), shared by the blocks of type 7 and the inlines ----

    SGCL_API size_t skip_html_space(std::string_view s, size_t i) noexcept;

    // An open tag at s[i] ('<'): its end, or npos
    SGCL_API size_t scan_open_tag(std::string_view s, size_t i) noexcept;

    // A closing tag at s[i] ('<'): its end, or npos
    SGCL_API size_t scan_close_tag(std::string_view s, size_t i) noexcept;

    // Any raw HTML at s[i] ('<'): a tag, a comment, a processing
    // instruction, a declaration or a CDATA section; its end, or npos
    SGCL_API size_t scan_raw_html(std::string_view s, size_t i) noexcept;

    // The cells of a row of a table: split at the pipes not escaped, the
    // outer ones dropped, each trimmed, "\|" made "|"
    SGCL_API std::vector<std::string> table_cells(std::string_view row);

    // A delimiter row of a table: its alignments, or empty when it is not
    // one (a pipe somewhere, each cell :?-+:?)
    SGCL_API std::vector<markdown_align> delimiter_row(std::string_view row);

    // The same two answers counted, nothing allocated: the cells table_cells
    // splits a row into, and the columns of a delimiter row (0: none), so
    // that a paragraph's line under which no table can start costs no cell
    SGCL_API size_t table_cell_count(std::string_view row) noexcept;
    SGCL_API size_t delimiter_columns(std::string_view row) noexcept;

    // What reading blocks keeps of a block
    struct BlockState {
        int start_line = 0, end_line = 0;
        int marker_offset = 0, padding = 0;
        int fence_length = 0, fence_offset = 0;
        int html_type = 0;
        int visible = 0;                 // an item's children not hidden (has_content)
        int aligns = -1;                 // a table's columns: its place in Blocks::table_aligns (close-txt T16)
        bool fenced = false;
        char fence_char = 0;
        bool item_blank_start = false;   // an item whose first line was only its marker
        bool table_refused = false;      // a paragraph where a delimiter row met a header of another count:
                                         // no table starts in it after (cmark-gfm)
    };

    class Blocks {
    public:
        Blocks(Tree& tree, References& refs, const markdown_options& o)
        : t(tree)
        , refs(refs)
        , o(o) {
            doc = t.make(Kind::document);
            states.reserve(256);
            tip = doc;
        }

        int doc = -1;
        std::vector<int> leaves;   // paragraphs, headings and table cells, in order
        std::vector<std::vector<markdown_align>> table_aligns;   // the columns of each table

        // size: the length of the text as given (before NUL became U+FFFD)
        SGCL_API void run(std::string_view text, size_t size);

    private:
        Tree& t;
        References& refs;
        const markdown_options& o;
        int tip = -1;
        int line_no = 0;
        std::string_view ln;
        size_t offset = 0, column = 0, first_nonspace = 0, first_nonspace_column = 0, indent = 0;
        bool blank = false, partial_tab = false;
        int last_matched = -1;
        bool unmatched_closed = false;
        int marked = -1;   // the deepest block whose marker this line held ('>' or a list marker)
        std::vector<BlockState> states;
        static constexpr size_t PadCellsFloor = 2048;
        size_t pad_left = PadCellsFloor;   // the empty cells rows may still be padded with

        SGCL_API BlockState& st(int n);
        int uniform_line = 0;
        size_t uniform_from = 0;
        char uniform_char = 0;

        char peek(size_t i) const noexcept {
            return i < ln.size() ? ln[i] : '\0';
        }

        SGCL_API void find_nonspace();

        SGCL_API void advance(size_t count, bool columns);

        SGCL_API void advance_to_nonspace();

        // the rest of the line into a leaf that keeps its white space
        SGCL_API void add_line(int b);

        SGCL_API void close_unmatched();

        SGCL_API int add_child(int parent, Kind k);

        // an item that holds a block (a paragraph of only definitions is
        // gone): a count kept as children come and hide, not a walk of the
        // children on every blank line
        bool has_content(int item) const noexcept {
            return states[size_t(t.nodes[size_t(item)].state)].visible > 0;   // an item has its state (add_child)
        }

        void close_leaf(int b) {
            finalize(b);
            tip = t[b].parent;
        }

        // ---- the starts of blocks, at first_nonspace ----

        SGCL_API bool atx_heading(int& container);

        SGCL_API bool fence_start(int& container);

        SGCL_API int html_start(bool interrupts_paragraph) const;

        SGCL_API static bool html_ends(int type, std::string_view s);

        // a setext underline: its level, or 0
        SGCL_API int setext_level() const;

        SGCL_API bool thematic_break();

        // a list marker: its kind and the item it opens
        SGCL_API bool list_item(int& container, bool interrupts_paragraph);

        // ---- one line ----

        SGCL_API void line(std::string_view text);

        SGCL_API void close_unmatched_from(int keep);

        // this line belongs to b and its ancestors: b's last line, which its
        // ancestors take when b closes (finalize). Not a walk to the root on
        // every line: a lazy continuation line holds no marker of the blocks
        // it passes, and 100 000 of them under 100 000 '>' were 10^10 steps
        void mark_lines(int b) noexcept {
            states[size_t(t[b].state)].end_line = line_no;   // every block marked has its state (add_child)
        }

        SGCL_API void add_row(int table, std::vector<std::string> cells, bool head);

        SGCL_API void finalize(int b);
    };

    // ---- inlines ----

    // The run of a domain's characters at s[i]: segments of ASCII letters and
    // digits, '-', '_' (an escaped "\_" counted as one) and every byte above
    // 0x7F, between dots each followed by such a character. A domain
    // starting at any character of a segment inside the run ends where the
    // run does, so one scan answers every start in it
    struct DomainRun {
        size_t from = std::string_view::npos;   // where the scan began
        size_t end = 0;                         // where the run ends
        size_t last_dot = std::string_view::npos;
        size_t last_under = std::string_view::npos;     // the last '_' after last_dot
        size_t under_before = std::string_view::npos;   // the last '_' of the segment before last_dot
    };
    SGCL_API DomainRun scan_domain_run(std::string_view s, size_t i) noexcept;

    // the domain at q, a character of a segment of r: its end, or npos
    // (at least one dot where need_dot; no '_' in the last two segments)
    inline size_t domain_end(const DomainRun& r, size_t q, bool need_dot) noexcept {
        const bool dot = r.last_dot != std::string_view::npos && r.last_dot > q;
        const bool under_last = r.last_under != std::string_view::npos && r.last_under >= q;
        const bool under_before = dot && r.under_before != std::string_view::npos && r.under_before >= q;
        return q >= r.end || (need_dot && !dot) || under_last || under_before ? std::string_view::npos : r.end;
    }

    class Inlines {
    public:
        // expand: the bytes of destinations and titles the references of
        // the document may copy into its links, in all
        SGCL_API Inlines(Tree& tree, const References& refs, const markdown_options& o, size_t expand);

        // the inlines of a leaf's text, as its children
        SGCL_API void parse(int leaf, std::string_view text);

    private:
        Tree& t;
        const References& refs;
        const markdown_options& o;
        size_t expand_left;        // what references may still copy (cmark's limit on expansion)
        sgcl::detail::ByteClass specials;   // the bytes where plain text stops
        sgcl::detail::ByteClass marks;      // '.' and ':', where a www or URL autolink is looked for
        int parent = -1;
        std::string_view s;
        size_t pos = 0;

        struct Delim {
            int node;
            char ch;
            int count, orig;
            bool can_open, can_close;
            int prev, next;
        };
        std::vector<Delim> delims;
        int top = -1;

        struct Bracket {
            int node;
            int bottom;      // the delimiter on top when it was opened
            size_t after;    // the text's first byte
            bool image;
        };
        std::vector<Bracket> brackets;
        // The links' brackets below this place are inactive (a link may not
        // hold a link): a mark moved by each link, not a walk of the stack,
        // which the images' brackets (never made inactive) kept long — [ or
        // ![ × 200 000 and [a](b) × 100 000 were quadratic (cmark's
        // no_link_openers)
        size_t inactive_below = 0;
        // The backtick runs after the first opening run that found no
        // closer (CommonMark 0.31 6.1), read once in one pass: for each
        // length, the last place a run of it begins, so that every later
        // opening run is answered at once (a closer of its length lies
        // after it or none does). A forward scan per opening run was k
        // scans to the end for k lengths, k up to sqrt(2n): "`a``a```a…"
        // of 1 MiB took 354 ms. Lengths up to `short_max` (about
        // sqrt(2·rest), the most distinct ones the rest can hold) are a
        // vector indexed by the length; a longer run takes more than
        // `short_max` bytes, so they are at most rest / short_max pairs,
        // sorted by length once
        bool runs_read = false;
        size_t runs_short_max = 0;
        std::vector<size_t> runs_short;                        // [length]: the last start + 1, 0 for none
        std::vector<std::pair<size_t, size_t>> runs_long;      // (length, start), sorted
        SGCL_API void read_runs(size_t from);
        SGCL_API bool closer_after(size_t length, size_t at) const noexcept;
        size_t html_end[4] = {0, 0, 0, 0};             // "-->", "?>", "]]>", ">": the next one found
        bool html_end_known[4] = {false, false, false, false};

        int add(Kind k) {
            int n = t.make(k);
            t[n].open = false;
            t.append_child(parent, n);
            return n;
        }

        // plain text, joined to the text before it unless that is a delimiter's
        void text(std::string_view x) {
            int last = t[parent].last;
            if (last >= 0 && t[last].k == Kind::text && t[last].marker == 0) {
                t.join(last, x);
                return;
            }
            int n = add(Kind::text);
            if (t.in_raw(x)) {
                t.raw_slice(n, x);
            } else {
                t.chars_set(n, x);
            }
        }

        // a delimiter's or a bracket's text: a slice of the content
        SGCL_API int special_text(std::string_view x);

        bool special(char c) const noexcept {
            return specials.contains(static_cast<unsigned char>(c));
        }

        void skip_line_start() {
            while (pos < s.size() && is_space_tab(s[pos])) {
                ++pos;
            }
        }

        SGCL_API void step();

        SGCL_API void newline();

        SGCL_API void code_span();

        SGCL_API char32_t before(size_t i) const;

        SGCL_API char32_t after(size_t i) const;

        SGCL_API void delimiter_run(char c);

        SGCL_API void remove_delim(int d);

        static int char_index(char c) noexcept {
            return c == '*' ? 0 : c == '_' ? 1 : 2;
        }

        // the emphasis of the delimiters above bottom (CommonMark's
        // "process emphasis")
        SGCL_API void process_emphasis(int bottom);

        SGCL_API size_t skip_space(size_t i) const;

        SGCL_API void close_bracket();

        void pop_bracket() noexcept {
            brackets.pop_back();
            inactive_below = std::min(inactive_below, brackets.size());
        }

        SGCL_API void angle();

        // the next terminator of a comment, a processing instruction, a CDATA
        // section or a declaration, found once for the whole text
        SGCL_API size_t find_end(int which, std::string_view what, size_t from);

        // raw HTML at s[i] ('<'), its terminators searched once
        SGCL_API size_t raw_html_at(size_t i);

        // an e-mail address at s[i] closed by '>': the position of '>', or npos
        SGCL_API size_t email_autolink(size_t i) const;

        // GitHub's extended www and URL autolinks (GFM 6.9) in the plain run
        // [pos, end): read from the text as written, its escapes and entity
        // references not yet decoded, as cmark-gfm reads them; none while a
        // bracket is open. The first one made, with the text before it, and
        // pos after it: true; none: false
        SGCL_API bool extended_autolink(size_t end);

        // the last domain run scanned: a www candidate inside it (after a '_')
        // is answered from it, not scanned again
        DomainRun domains;

        // the end of the plain run a link was made in, valid while pos lies
        // before it: the step after the link goes on in the same run, which
        // holds no special byte, and does not scan it again (a line of k
        // links was k scans to its end)
        size_t run_end = 0;

        // adjacent texts joined, empty ones dropped
        SGCL_API void tidy(int leaf);
    };

    // ---- GitHub's extended autolinks ----

    inline bool autolink_boundary(char c) noexcept {
        return c == ' ' || c == '\t' || c == '\n' || c == '*' || c == '_' || c == '~' || c == '(';
    }

    // The end of a www or URL autolink s[begin, end), read as written: its
    // trailing ?, !, ., ,, :, *, _, ~ (GFM 6.9), ' and " (cmark-gfm) left
    // out; a ';' left out with the '&' and alphanumerics before it where
    // they stand, else kept, the end (6.9; cmark-gfm leaves out every
    // trailing ';'); a ')' left
    // out while the link holds more ')' than '('. The parentheses are
    // counted once, so a run of them costs a step each
    SGCL_API size_t trim_autolink(std::string_view s, size_t begin, size_t end) noexcept;

    // whether a text may hold an e-mail or protocol autolink: an '@'
    SGCL_API bool may_autolink(std::string_view s) noexcept;

    // One text node outside links: its e-mail addresses, wherever they begin,
    // and its mailto: and xmpp: autolinks (GFM 6.9, examples 630 to 635) made
    // link nodes
    SGCL_API void autolink_text(Tree& t, int node);

    // ---- the whole document ----

    SGCL_API int parse_document(Tree& t, std::string_view text, const markdown_options& o);

    // ---- HTML ----

    SGCL_API void escape_html(StringOut& out, std::string_view s);

    // a URL as an attribute: the characters a URL may hold kept, the rest
    // percent-encoded (an encoding already there kept), '&' an entity
    SGCL_API void escape_href(StringOut& out, std::string_view s);

    SGCL_API bool unsafe_url(std::string_view url);

    // GitHub's tag filter: the '<' of these tags written as "&lt;"
    SGCL_API void filtered_html(StringOut& out, std::string_view s);

    // The HTML of a tree, as cmark writes it, over a view of the arena or of
    // the managed nodes; without recursion
    template<class V>
    class HtmlWriter {
    public:
        using N = typename V::node;

        HtmlWriter(const V& view, const markdown_options& o, StringOut& out)
        : v(view)
        , o(o)
        , out(out) {
        }

        void run(N root) {
            // a walk by the links of the tree, without a stack: down to the
            // first child, on to the next sibling, up past the last
            N n = root;
            for (;;) {
                bool open = enter(n);
                if (open && v.valid(v.first(n))) {
                    n = v.first(n);
                    continue;
                }
                if (open) {
                    leave(n);
                }
                while (n != root && !v.valid(v.next(n))) {
                    n = v.parent(n);
                    leave(n);
                }
                if (n == root) {
                    return;
                }
                n = v.next(n);
            }
        }

    private:
        const V& v;
        const markdown_options& o;
        StringOut& out;

        void cr() {
            if (!out.empty() && out.back() != '\n') {
                out.push_back('\n');
            }
        }

        bool tight_paragraph(N n) const {
            N item = v.parent(n);
            if (!v.valid(item) || v.k(item) != Kind::item) {
                return false;
            }
            N list = v.parent(item);
            return v.valid(list) && v.tight(list);
        }

        void raw(std::string_view html) {
            if (!o.raw_html) {
                out += "<!-- raw HTML omitted -->";
            } else if (o.tag_filter) {
                filtered_html(out, html);
            } else {
                out.append(html);
            }
        }

        void href(std::string_view url) {
            if (!(o.safe_urls && unsafe_url(url))) {
                escape_href(out, url);
            }
        }

        // the plain text of an image's description, for its alt
        void plain(N n) {
            std::vector<N> stack, kids;
            v.children(n, kids);
            for (size_t i = kids.size(); i-- > 0;) {
                stack.push_back(kids[i]);
            }
            while (!stack.empty()) {
                N c = stack.back();
                stack.pop_back();
                switch (v.k(c)) {
                    case Kind::text:
                    case Kind::code:
                    case Kind::html_inline:
                        escape_html(out, v.literal(c));
                        break;
                    case Kind::soft_break:
                    case Kind::line_break:
                        out.push_back(' ');
                        break;
                    default:
                        kids.clear();
                        v.children(c, kids);
                        for (size_t i = kids.size(); i-- > 0;) {
                            stack.push_back(kids[i]);
                        }
                }
            }
        }

        bool enter(N n) {
            switch (v.k(n)) {
                case Kind::document:
                    return true;
                case Kind::block_quote:
                    cr();
                    out += "<blockquote>\n";
                    return true;
                case Kind::list:
                    cr();
                    if (!v.ordered(n)) {
                        out += "<ul>\n";
                    } else if (v.start(n) == 1) {
                        out += "<ol>\n";
                    } else {
                        out += "<ol start=\"" + std::to_string(v.start(n)) + "\">\n";
                    }
                    return true;
                case Kind::item:
                    cr();
                    out += "<li>";
                    if (v.checked(n) >= 0) {
                        out += v.checked(n) ? "<input type=\"checkbox\" checked=\"\" disabled=\"\" /> "
                                            : "<input type=\"checkbox\" disabled=\"\" /> ";
                    }
                    return true;
                case Kind::paragraph:
                    if (!tight_paragraph(n)) {
                        cr();
                        out += "<p>";
                    }
                    return true;
                case Kind::heading:
                    cr();
                    out += "<h" + std::to_string(v.level(n)) + ">";
                    return true;
                case Kind::code_block: {
                    cr();
                    out += "<pre><code";
                    std::string_view info = v.info(n);
                    size_t word = 0;
                    while (word < info.size() && !is_space_tab(info[word])) {
                        ++word;
                    }
                    if (word > 0) {
                        out += " class=\"language-";
                        escape_html(out, info.substr(0, word));
                        out += "\"";
                    }
                    out += ">";
                    escape_html(out, v.literal(n));
                    out += "</code></pre>\n";
                    return false;
                }
                case Kind::html_block:
                    cr();
                    raw(v.literal(n));
                    cr();
                    return false;
                case Kind::thematic_break:
                    cr();
                    out += "<hr />\n";
                    return false;
                case Kind::table:
                    cr();
                    out += "<table>\n";
                    return true;
                case Kind::table_row:
                    if (v.header(n)) {
                        out += "<thead>\n";
                    } else if (v.valid(v.previous(n)) && v.header(v.previous(n))) {
                        out += "<tbody>\n";
                    }
                    out += "<tr>\n";
                    return true;
                case Kind::table_cell: {
                    out += v.header(n) ? "<th" : "<td";
                    markdown_align a = v.align(n);
                    if (a != markdown_align::none) {
                        out += a == markdown_align::left ? " align=\"left\""
                               : a == markdown_align::center ? " align=\"center\""
                                                             : " align=\"right\"";
                    }
                    out += ">";
                    return true;
                }
                case Kind::text:
                    escape_html(out, v.literal(n));
                    return false;
                case Kind::soft_break:
                    out += o.hard_breaks ? "<br />\n" : "\n";
                    return false;
                case Kind::line_break:
                    out += "<br />\n";
                    return false;
                case Kind::code:
                    out += "<code>";
                    escape_html(out, v.literal(n));
                    out += "</code>";
                    return false;
                case Kind::html_inline:
                    raw(v.literal(n));
                    return false;
                case Kind::emphasis:
                    out += "<em>";
                    return true;
                case Kind::strong:
                    out += "<strong>";
                    return true;
                case Kind::strikethrough:
                    out += "<del>";
                    return true;
                case Kind::link:
                    out += "<a href=\"";
                    href(v.url(n));
                    out += "\"";
                    if (!v.title(n).empty()) {
                        out += " title=\"";
                        escape_html(out, v.title(n));
                        out += "\"";
                    }
                    out += ">";
                    return true;
                case Kind::image:
                    out += "<img src=\"";
                    href(v.url(n));
                    out += "\" alt=\"";
                    plain(n);
                    out += "\"";
                    if (!v.title(n).empty()) {
                        out += " title=\"";
                        escape_html(out, v.title(n));
                        out += "\"";
                    }
                    out += " />";
                    return false;
            }
            return false;
        }

        void leave(N n) {
            switch (v.k(n)) {
                case Kind::block_quote:
                    cr();
                    out += "</blockquote>\n";
                    break;
                case Kind::list:
                    cr();
                    out += v.ordered(n) ? "</ol>\n" : "</ul>\n";
                    break;
                case Kind::item:
                    out += "</li>\n";
                    break;
                case Kind::paragraph:
                    if (!tight_paragraph(n)) {
                        out += "</p>\n";
                    }
                    break;
                case Kind::heading:
                    out += "</h" + std::to_string(v.level(n)) + ">\n";
                    break;
                case Kind::table: {
                    // a body ends with the table
                    bool body = false;
                    std::vector<N> rows;
                    v.children(n, rows);
                    for (N r : rows) {
                        body = body || !v.header(r);
                    }
                    if (body) {
                        out += "</tbody>\n";
                    }
                    out += "</table>\n";
                    break;
                }
                case Kind::table_row:
                    out += "</tr>\n";
                    if (v.header(n)) {
                        out += "</thead>\n";
                    }
                    break;
                case Kind::table_cell:
                    out += v.header(n) ? "</th>\n" : "</td>\n";
                    break;
                case Kind::emphasis:
                    out += "</em>";
                    break;
                case Kind::strong:
                    out += "</strong>";
                    break;
                case Kind::strikethrough:
                    out += "</del>";
                    break;
                case Kind::link:
                    out += "</a>";
                    break;
                default:
                    break;
            }
        }
    };

    // The arena seen by the writer
    struct ArenaView {
        const Tree& t;
        using node = int;

        bool valid(int n) const noexcept {
            return n >= 0;
        }
        Kind k(int n) const noexcept {
            return t.nodes[size_t(n)].k;
        }
        int parent(int n) const noexcept {
            return t.nodes[size_t(n)].parent;
        }
        int previous(int n) const noexcept {
            return t.nodes[size_t(n)].prev;
        }
        void children(int n, std::vector<int>& out) const {
            for (int c = t.nodes[size_t(n)].first; c >= 0; c = t.nodes[size_t(c)].next) {
                out.push_back(c);
            }
        }
        int first(int n) const noexcept {
            return t.nodes[size_t(n)].first;
        }
        int next(int n) const noexcept {
            return t.nodes[size_t(n)].next;
        }
        std::string_view literal(int n) const noexcept {
            return t.literal(n);
        }
        std::string_view url(int n) const noexcept {
            return t.url(n);
        }
        std::string_view title(int n) const noexcept {
            return t.title(n);
        }
        std::string_view info(int n) const noexcept {
            return t.info(n);
        }
        int level(int n) const noexcept {
            return t.nodes[size_t(n)].level;
        }
        bool ordered(int n) const noexcept {
            return t.nodes[size_t(n)].ordered;
        }
        int start(int n) const noexcept {
            return t.nodes[size_t(n)].start;
        }
        bool tight(int n) const noexcept {
            return t.nodes[size_t(n)].tight;
        }
        int checked(int n) const noexcept {
            return t.nodes[size_t(n)].checked;
        }
        markdown_align align(int n) const noexcept {
            return t.nodes[size_t(n)].align;
        }
        bool header(int n) const noexcept {
            return t.nodes[size_t(n)].level == 1;
        }
    };

    SGCL_API string to_html(std::string_view text, const markdown_options& o);
}
