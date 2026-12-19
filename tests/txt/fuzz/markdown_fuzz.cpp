//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Markdown on any text. The first byte picks the options; the rest is the
// text, read where libFuzzer put it (never a managed copy, where ASan does
// not see a read past the end). What must hold:
//   - the HTML written from the arena equals the HTML of the managed tree;
//   - safe (the defaults), the HTML read back by the HTML parser holds only
//     the elements Markdown writes, no event handler, and no link or image
//     to javascript:, vbscript: or file:;
//   - with the extended autolinks, each www or URL autolink's text is a piece
//     of its leaf's content as written, ending inside it, at the end the
//     rules of GFM 6.9 and cmark-gfm give the run of characters up to white
//     space or '<' (the model below writes the rules again), and its
//     destination is its text, after "http://" for a www link.
// How many inputs made two or more extended autolinks on one line of a leaf
// (where each link's step once scanned the rest of the line again) is
// printed at the end; a run of 1000 inputs with extended autolinks reaching
// none fails.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/markdown_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>
#include <src/txt/html_state.h>       // the library's own: HtmlBuilder
#include <src/txt/markdown_state.h>   // the library's own: md::to_html, MarkdownBuilder
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool lower_starts(std::string_view s, std::string_view p) {
        size_t i = 0;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) {
            ++i;
        }
        if (s.size() - i < p.size()) {
            return false;
        }
        for (size_t k = 0; k < p.size(); ++k) {
            char c = s[i + k] >= 'A' && s[i + k] <= 'Z' ? char(s[i + k] + 32) : s[i + k];
            if (c != p[k]) {
                return false;
            }
        }
        return true;
    }

    // GFM 6.9's end of a www or URL autolink over the run x (up to white space
    // or '<'), written again from the section and cmark-gfm's answers: a
    // trailing ?, !, ., ,, :, *, _, ~, ' or " left out; a ';' left out with
    // '&' and the alphanumerics before it where they stand, else kept, the
    // end; a ')' left out
    // while the run holds more ')' than '('
    size_t model_end(std::string_view x) {
        size_t open = 0, close = 0;
        for (char c : x) {
            open += c == '(';
            close += c == ')';
        }
        size_t e = x.size();
        while (e > 0) {
            const char c = x[e - 1];
            if (std::string_view("?!.,:*_~'\"").find(c) != std::string_view::npos) {
                --e;
            } else if (c == ')' && close > open) {
                --close;
                --e;
            } else if (c == ';') {
                size_t k = e - 1;
                while (k > 0 && ((x[k - 1] | 32) - 'a' < 26u || x[k - 1] - '0' < 10u)) {
                    --k;
                }
                if (!(k > 0 && x[k - 1] == '&' && k < e - 1)) {
                    break;   // a ';' after no entity-like name stays
                }
                e = k - 1;
            } else {
                break;
            }
        }
        return e;
    }

    // the inputs with extended autolinks, and those with two or more on one
    // line of a leaf
    struct Reach {
        size_t linked = 0, line_of_links = 0;
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "markdown_fuzz: %zu inputs with extended autolinks, %zu with two or more on one line\n",
                     reach.linked, reach.line_of_links);
        if (reach.linked >= ReachInputs && reach.line_of_links == 0) {
            __builtin_trap();
        }
    }

    // the extended www and URL autolinks of the parse, each against the model
    void autolink_ends(std::string_view text, const txt::markdown_options& o) {
        static const bool reported = std::atexit(report_reach) == 0;
        (void)reported;
        namespace md = txt::detail::md;
        md::Tree t;
        md::parse_document(t, text, o);
        int prev_leaf = -1;          // the leaf of the link before, made just before this one in the leaf's order
        size_t prev_end = 0;         // where its text ends in raw
        bool linked = false, line_of_links = false;
        for (size_t n = 0; n < t.nodes.size(); ++n) {
            const md::Node& link = t.nodes[n];
            if (link.k != md::Kind::link || link.marker != 'x') {
                continue;
            }
            check(link.first >= 0 && link.first == link.last);
            // the leaf the link stands in: a paragraph, a heading or a cell,
            // its content in raw beside the other leaves' (a cell's run would
            // read on into the next cell's)
            int leaf = link.parent;
            while (leaf >= 0 && t.nodes[size_t(leaf)].k != md::Kind::paragraph &&
                   t.nodes[size_t(leaf)].k != md::Kind::heading && t.nodes[size_t(leaf)].k != md::Kind::table_cell) {
                leaf = t.nodes[size_t(leaf)].parent;
            }
            check(leaf >= 0 && !t.nodes[size_t(leaf)].in_chars);
            const size_t content_end = size_t(t.nodes[size_t(leaf)].lit) + t.nodes[size_t(leaf)].lit_len;
            const md::Node& x = t.nodes[size_t(link.first)];
            check(x.k == md::Kind::text && !x.in_chars && x.lit_len > 0 && x.lit >= t.nodes[size_t(leaf)].lit &&
                  x.lit + x.lit_len <= content_end && content_end <= t.raw.size());
            const std::string_view lit = t.literal(link.first);
            const std::string_view url = t.url(int(n));
            check(url == lit || (url.size() == lit.size() + 7 && url.substr(0, 7) == "http://" && url.substr(7) == lit));
            size_t run = x.lit + x.lit_len;
            while (run < content_end && t.raw[run] != ' ' && t.raw[run] != '\t' && t.raw[run] != '\n' && t.raw[run] != '<') {
                ++run;
            }
            check(model_end(std::string_view(t.raw).substr(x.lit, run - x.lit)) == x.lit_len);
            // a link after another in the same leaf with no line end between
            if (leaf == prev_leaf && prev_end <= x.lit &&
                std::string_view(t.raw).substr(prev_end, x.lit - prev_end).find('\n') == std::string_view::npos) {
                line_of_links = true;
            }
            linked = true;
            prev_leaf = leaf;
            prev_end = size_t(x.lit) + x.lit_len;
        }
        reach.linked += linked;
        reach.line_of_links += line_of_links;
    }

    void safe_html(const string& out) {
        static const char* const allowed[] = {"html", "head", "body", "p", "h1", "h2", "h3", "h4", "h5", "h6", "ul",
                                              "ol", "li", "blockquote", "pre", "code", "hr", "table", "thead",
                                              "tbody", "tr", "th", "td", "em", "strong", "del", "a", "img", "br",
                                              "input"};
        txt::html_options po;
        po.scripting = false;
        sgcl_fuzz::exact html(out.as_string_view());   // read from a buffer of exactly its size
        auto d = txt::detail::HtmlBuilder::parse_fragment(html.view(), "body", po);
        vector<txt::html_node> stack;
        stack.push_back(d.root());
        while (!stack.empty()) {
            txt::html_node n = stack.back();
            stack.pop_back();
            if (n.kind() == txt::html_node_kind::element) {
                bool ok = false;
                for (const char* a : allowed) {
                    ok = ok || n.name().as_string_view() == a;
                }
                check(ok);
                for (const auto& at : n.attributes()) {
                    check(!lower_starts(at.name.as_string_view(), "on"));
                    if (at.name == string("href") || at.name == string("src")) {
                        check(!lower_starts(at.value.as_string_view(), "javascript:") &&
                              !lower_starts(at.value.as_string_view(), "vbscript:") && !lower_starts(at.value.as_string_view(), "file:"));
                    }
                }
            }
            for (size_t k = 0; k < n.size(); ++k) {
                stack.push_back(n[k]);
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    txt::markdown_options o;
    o.tables = mode & 1;
    o.strikethrough = mode & 2;
    o.autolinks = mode & 4;
    o.task_lists = mode & 8;
    o.hard_breaks = mode & 16;
    bool raw = mode & 32;
    o.raw_html = raw;
    string arena = txt::detail::md::to_html(text, o);   // the arena writer's HTML (a sgcl::string since diet-b 1, 5dceb1444)
    auto doc = txt::detail::MarkdownBuilder::parse(text, o);
    string tree = doc.to_html();
    check(tree.as_string_view() == arena.as_string_view());
    if (o.autolinks) {
        // the harness's own model and tree, not the reader's memory
        sgcl_fuzz::unmetered off;
        autolink_ends(text, o);
    }
    if (!raw) {
        // the HTML read back by the HTML parser: the harness's own check,
        // not the Markdown reader's memory
        sgcl_fuzz::unmetered off;
        safe_html(tree);
    }
    return 0;
}
