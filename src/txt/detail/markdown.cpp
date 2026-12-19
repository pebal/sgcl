//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/txt/detail/markdown.h, the library's own header (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/detail/case_tables.h>
#include <sgcl/txt/markdown.h>
#include <sgcl/txt/properties.h>
#include <src/txt/detail/html_entities.h>
#include <src/txt/detail/markdown.h>
#include <src/core/detail/text_simd.h>
#include <src/txt/detail/string_out.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt::detail::md {
    void Tree::grow(std::string& pool, Node& x, std::string_view more) {
        if (x.lit_len == 0) {
            x.lit = uint32_t(pool.size());
        } else if (x.lit + x.lit_len != pool.size()) {
            size_t from = x.lit;
            x.lit = uint32_t(pool.size());
            pool.append(pool, from, x.lit_len);   // a copy of itself: std::string allows it
        }
        pool.append(more);
        x.lit_len += uint32_t(more.size());
    }

    Inlines::Inlines(Tree& tree, const References& refs, const markdown_options& o, size_t expand)
    : t(tree)
    , refs(refs)
    , o(o)
    , expand_left(expand) {
        for (unsigned char c : std::string_view("\n\\`*_[]!<&")) {
            specials.add(c);
        }
        if (o.strikethrough) {
            specials.add('~');
        }
        specials.finish();
        marks.add('.');
        marks.add(':');
        marks.finish();
    }

    size_t Inlines::skip_space(size_t i) const {
        while (i < s.size() && is_space_tab(s[i])) {
            ++i;
        }
        return i;
    }

    // The runs between the four specials in one append each, found sixteen
    // bytes a step
    void escape_html(StringOut& out, std::string_view s) {
        namespace ts = sgcl::detail::text_simd;
        const auto marks = ts::small_set('&', '<', '>', '"');
        const char* p = s.data();
        const char* const end = p + s.size();
        for (;;) {
            const char* q = ts::find_first_of(p, end, marks);
            out.append(p, size_t(q - p));
            if (q == end) {
                return;
            }
            char c = *q;
            out.append(c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : "&quot;");
            p = q + 1;
        }
    }

    void escape_href(StringOut& out, std::string_view s) {
        static const char* hex = "0123456789ABCDEF";
        for (size_t i = 0; i < s.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            if (is_ascii_alnum(char(c)) || std::strchr("-_.+!*(),%#@?=;:/$~", c) != nullptr) {
                out.push_back(char(c));
            } else if (c == '&') {
                out += "&amp;";
            } else {
                out.push_back('%');
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 15]);
            }
        }
    }

    bool unsafe_url(std::string_view url) {
        auto has = [&](std::string_view p) { return starts_with_ci(url, 0, p); };
        if (has("data:")) {
            return !(has("data:image/png") || has("data:image/gif") || has("data:image/jpeg") ||
                     has("data:image/webp"));
        }
        return has("javascript:") || has("vbscript:") || has("file:");
    }

    void filtered_html(StringOut& out, std::string_view s) {
        static constexpr std::string_view tags[] = {"title", "textarea", "style", "xmp", "iframe",
                                                    "noembed", "noframes", "script", "plaintext"};
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '<') {
                size_t j = i + 1 + (i + 1 < s.size() && s[i + 1] == '/' ? 1 : 0);
                bool hit = false;
                for (std::string_view tag : tags) {
                    if (starts_with_ci(s, j, tag)) {
                        char after = j + tag.size() < s.size() ? s[j + tag.size()] : '\0';
                        if (after == '\0' || after == '>' || after == '/' || after == ' ' || after == '\t' ||
                            after == '\n' || after == '\r' || after == '\f') {
                            hit = true;
                            break;
                        }
                    }
                }
                if (hit) {
                    out += "&lt;";
                    continue;
                }
            }
            out.push_back(s[i]);
        }
    }

    string to_html(std::string_view text, const markdown_options& o) {
        Tree t;
        t.nodes.reserve(text.size() / 8 + 16);
        int doc = parse_document(t, text, o);
        // the HTML straight into its string (DESIGN 1028): no room reserved,
        // since the text is no bound of it (a list of one-character lines
        // writes several times its text); the builder doubles, and its last
        // room is the string's object when the text fills half of it
        StringOut out;
        ArenaView view{t};
        HtmlWriter<ArenaView>(view, o, out).run(doc);
        return out.finish();
    }
}

namespace sgcl::inline v1::txt::detail::md {
    bool is_unicode_space(char32_t c) noexcept {
        if (c < 0x80) {
            return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r';
        }
        return category_of_fn(c) == category::space_separator;
    }

    bool is_unicode_punct(char32_t c) noexcept {
        if (c < 0x80) {
            return is_ascii_punct(char(c));
        }
        return is_category(c, category::connector_punctuation, category::other_symbol);
    }

    void put_utf8(std::string& out, char32_t c) {
        if (c < 0x80) {
            out.push_back(char(c));
        } else if (c < 0x800) {
            out.push_back(char(0xC0 | (c >> 6)));
            out.push_back(char(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(char(0xE0 | (c >> 12)));
            out.push_back(char(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(char(0x80 | (c & 0x3F)));
        } else {
            out.push_back(char(0xF0 | (c >> 18)));
            out.push_back(char(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(char(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(char(0x80 | (c & 0x3F)));
        }
    }

    size_t entity(std::string_view s, size_t i, std::string& out) {
        if (i + 2 >= s.size() || s[i] != '&') {
            return 0;
        }
        if (s[i + 1] == '#') {
            size_t j = i + 2;
            bool hex = j < s.size() && (s[j] == 'x' || s[j] == 'X');
            if (hex) {
                ++j;
            }
            size_t begin = j;
            uint32_t v = 0;
            while (j < s.size() && (hex ? std::isxdigit(static_cast<unsigned char>(s[j])) : is_ascii_digit(s[j]))) {
                if (j - begin >= (hex ? 6 : 7)) {
                    return 0;
                }
                char c = s[j];
                v = v * (hex ? 16 : 10) + uint32_t(is_ascii_digit(c) ? c - '0' : ascii_lower(c) - 'a' + 10);
                ++j;
            }
            if (j == begin || j >= s.size() || s[j] != ';') {
                return 0;
            }
            if (v == 0 || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
                v = 0xFFFD;
            }
            put_utf8(out, char32_t(v));
            return j + 1 - i;
        }
        size_t j = i + 1;
        while (j < s.size() && is_ascii_alnum(s[j]) && j - i <= 32) {
            ++j;
        }
        if (j == i + 1 || j >= s.size() || s[j] != ';') {
            return 0;
        }
        std::string_view name = s.substr(i + 1, j - i);   // with its semicolon
        const auto* lo = std::begin(html::NamedReferences);
        const auto* hi = std::end(html::NamedReferences);
        const auto* it = std::lower_bound(lo, hi, name, [](const html::NamedReference& r, std::string_view k) {
            return r.name < k;
        });
        if (it == hi || it->name != name) {
            return 0;
        }
        put_utf8(out, it->first);
        if (it->second) {
            put_utf8(out, it->second);
        }
        return j + 1 - i;
    }

    std::string unescape(std::string_view s) {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            if (s[i] == '\\' && i + 1 < s.size() && is_ascii_punct(s[i + 1])) {
                out.push_back(s[i + 1]);
                i += 2;
            } else if (s[i] == '&') {
                size_t n = entity(s, i, out);
                if (n) {
                    i += n;
                } else {
                    out.push_back('&');
                    ++i;
                }
            } else {
                out.push_back(s[i++]);
            }
        }
        return out;
    }

    std::string label_key(std::string_view s) {
        std::string out;
        bool space = false;
        for (size_t i = 0; i < s.size();) {
            auto [c, n] = utf8::decode(s, i);
            i += n;
            if (is_unicode_space(c)) {
                space = !out.empty();
                continue;
            }
            if (space) {
                out.push_back(' ');
                space = false;
            }
            if (c < 0x80) {
                out.push_back(ascii_lower(char(c)));
            } else if (auto d = full_of(c, case_tables::FullFold)) {
                std::vector<char32_t> cps;
                append(cps, d);
                for (char32_t x : cps) {
                    put_utf8(out, x);
                }
            } else {
                put_utf8(out, unicode::to_lower(c));
            }
        }
        return out;
    }

    void Tree::raw_set(int n, std::string_view value) {
        Node& x = nodes[size_t(n)];
        x.lit = uint32_t(raw.size());
        x.lit_len = uint32_t(value.size());
        raw.append(value);
    }

    auto Tree::ex(int n) -> Extra& {
        Node& x = nodes[size_t(n)];
        if (x.extra < 0) {
            x.extra = int(extras.size());
            extras.emplace_back();
        }
        return extras[size_t(x.extra)];
    }

    void Tree::unlink(int c) {
        Node& n = nodes[size_t(c)];
        if (n.prev >= 0) {
            nodes[size_t(n.prev)].next = n.next;
        } else if (n.parent >= 0) {
            nodes[size_t(n.parent)].first = n.next;
        }
        if (n.next >= 0) {
            nodes[size_t(n.next)].prev = n.prev;
        } else if (n.parent >= 0) {
            nodes[size_t(n.parent)].last = n.prev;
        }
        n.parent = n.prev = n.next = -1;
    }

    void Tree::insert_after(int ref, int c) {
        Node& r = nodes[size_t(ref)];
        Node& n = nodes[size_t(c)];
        n.parent = r.parent;
        n.prev = ref;
        n.next = r.next;
        if (r.next >= 0) {
            nodes[size_t(r.next)].prev = c;
        } else if (r.parent >= 0) {
            nodes[size_t(r.parent)].last = c;
        }
        nodes[size_t(ref)].next = c;
    }

    size_t scan_destination(std::string_view s, size_t i, std::string& out) {
        if (i < s.size() && s[i] == '<') {
            size_t j = i + 1;
            while (j < s.size()) {
                char c = s[j];
                if (c == '>') {
                    out = unescape(s.substr(i + 1, j - i - 1));
                    return j + 1;
                }
                if (c == '<' || c == '\n' || c == '\r') {
                    return std::string_view::npos;
                }
                j += c == '\\' && j + 1 < s.size() && is_ascii_punct(s[j + 1]) ? 2 : 1;
            }
            return std::string_view::npos;
        }
        size_t j = i;
        int depth = 0;
        while (j < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[j]);
            if (c == '\\' && j + 1 < s.size() && is_ascii_punct(s[j + 1])) {
                j += 2;
                continue;
            }
            if (c <= 0x20 || c == 0x7F) {
                break;
            }
            if (c == '(') {
                if (++depth > 32) {
                    return std::string_view::npos;
                }
            } else if (c == ')') {
                if (depth == 0) {
                    break;
                }
                --depth;
            }
            ++j;
        }
        if (j == i || depth != 0) {
            return std::string_view::npos;
        }
        out = unescape(s.substr(i, j - i));
        return j;
    }

    size_t scan_title(std::string_view s, size_t i, std::string& out) {
        if (i >= s.size()) {
            return std::string_view::npos;
        }
        char open = s[i];
        char close = open == '(' ? ')' : open;
        if (open != '"' && open != '\'' && open != '(') {
            return std::string_view::npos;
        }
        size_t j = i + 1;
        while (j < s.size()) {
            char c = s[j];
            if (c == '\\' && j + 1 < s.size() && is_ascii_punct(s[j + 1])) {
                j += 2;
                continue;
            }
            if (c == close) {
                out = unescape(s.substr(i + 1, j - i - 1));
                return j + 1;
            }
            if (open == '(' && c == '(') {
                return std::string_view::npos;
            }
            ++j;
        }
        return std::string_view::npos;
    }

    size_t scan_label(std::string_view s, size_t i) {
        if (i >= s.size() || s[i] != '[') {
            return std::string_view::npos;
        }
        size_t j = i + 1;
        bool content = false;
        while (j < s.size()) {
            char c = s[j];
            if (c == '\\' && j + 1 < s.size() && is_ascii_punct(s[j + 1])) {
                content = true;
                j += 2;
            } else if (c == '[') {
                return std::string_view::npos;
            } else if (c == ']') {
                if (!content || j - i - 1 > 999) {
                    return std::string_view::npos;
                }
                return j + 1;
            } else {
                if (!is_space_tab(c) && c != '\n' && c != '\r') {
                    content = true;
                }
                ++j;
            }
            if (j - i - 1 > 999) {
                return std::string_view::npos;
            }
        }
        return std::string_view::npos;
    }

    size_t skip_space_one_newline(std::string_view s, size_t i, bool& newline) {
        newline = false;
        while (i < s.size() && is_space_tab(s[i])) {
            ++i;
        }
        if (i < s.size() && s[i] == '\n') {
            newline = true;
            ++i;
            while (i < s.size() && is_space_tab(s[i])) {
                ++i;
            }
        }
        return i;
    }

    size_t take_definitions(std::string_view s, References& refs) {
        size_t pos = 0;
        while (pos < s.size() && s[pos] == '[') {
            size_t end = scan_label(s, pos);
            if (end == std::string_view::npos || end >= s.size() || s[end] != ':') {
                break;
            }
            std::string label(s.substr(pos + 1, end - pos - 2));
            bool nl;
            size_t i = skip_space_one_newline(s, end + 1, nl);
            std::string url;
            size_t after = scan_destination(s, i, url);
            if (after == std::string_view::npos || (after == i)) {
                break;
            }
            // the destination must be followed by white space or the end
            size_t j = after;
            size_t k = skip_space_one_newline(s, j, nl);
            std::string title;
            size_t t_end = std::string_view::npos;
            if (k > j && k < s.size()) {
                t_end = scan_title(s, k, title);
            }
            size_t line_end = std::string_view::npos;
            if (t_end != std::string_view::npos) {
                size_t e = t_end;
                while (e < s.size() && is_space_tab(s[e])) {
                    ++e;
                }
                if (e >= s.size() || s[e] == '\n') {
                    line_end = e;
                } else {
                    title.clear();
                }
            }
            if (line_end == std::string_view::npos) {
                // no title: the destination ends its line
                size_t e = j;
                while (e < s.size() && is_space_tab(s[e])) {
                    ++e;
                }
                if (e < s.size() && s[e] != '\n') {
                    break;
                }
                if (j < s.size() && e == j && s[j] != '\n') {
                    break;
                }
                line_end = e;
                title.clear();
            }
            std::string key = label_key(label);
            if (!key.empty() && refs.find(key) == refs.end()) {
                refs.emplace(std::move(key), Reference{std::move(url), std::move(title)});
            }
            pos = line_end < s.size() ? line_end + 1 : s.size();
        }
        return pos;
    }

    bool can_contain(Kind parent, Kind child) noexcept {
        switch (parent) {
            case Kind::document:
            case Kind::block_quote:
            case Kind::item:
                return child != Kind::item;
            case Kind::list:
                return child == Kind::item;
            default:
                return false;
        }
    }

    bool block_tag(std::string_view name) noexcept {
        static constexpr std::string_view names[] = {
            "address", "article", "aside", "base", "basefont", "blockquote", "body", "caption", "center", "col",
            "colgroup", "dd", "details", "dialog", "dir", "div", "dl", "dt", "fieldset", "figcaption", "figure",
            "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hr", "html",
            "iframe", "legend", "li", "link", "main", "menu", "menuitem", "nav", "noframes", "ol", "optgroup",
            "option", "p", "param", "search", "section", "summary", "table", "tbody", "td", "tfoot", "th", "thead",
            "title", "tr", "track", "ul"};
        for (std::string_view n : names) {
            if (n.size() == name.size()) {
                bool same = true;
                for (size_t i = 0; i < n.size() && same; ++i) {
                    same = ascii_lower(name[i]) == n[i];
                }
                if (same) {
                    return true;
                }
            }
        }
        return false;
    }

    bool starts_with_ci(std::string_view s, size_t i, std::string_view p) noexcept {
        if (s.size() - i < p.size() || i > s.size()) {
            return false;
        }
        for (size_t k = 0; k < p.size(); ++k) {
            if (ascii_lower(s[i + k]) != p[k]) {
                return false;
            }
        }
        return true;
    }

    size_t skip_html_space(std::string_view s, size_t i) noexcept {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || s[i] == '\f')) {
            ++i;
        }
        return i;
    }

    size_t scan_open_tag(std::string_view s, size_t i) noexcept {
        size_t j = i + 1;
        if (j >= s.size() || !is_ascii_alpha(s[j])) {
            return std::string_view::npos;
        }
        while (j < s.size() && (is_ascii_alnum(s[j]) || s[j] == '-')) {
            ++j;
        }
        for (;;) {
            size_t k = skip_html_space(s, j);
            if (k >= s.size()) {
                return std::string_view::npos;
            }
            if (s[k] == '>') {
                return k + 1;
            }
            if (s[k] == '/') {
                return k + 1 < s.size() && s[k + 1] == '>' ? k + 2 : std::string_view::npos;
            }
            if (k == j) {
                return std::string_view::npos;   // an attribute needs white space before it
            }
            // an attribute name
            if (!(is_ascii_alpha(s[k]) || s[k] == '_' || s[k] == ':')) {
                return std::string_view::npos;
            }
            ++k;
            while (k < s.size() && (is_ascii_alnum(s[k]) || s[k] == '_' || s[k] == '.' || s[k] == ':' || s[k] == '-')) {
                ++k;
            }
            j = k;
            // a value
            size_t v = skip_html_space(s, k);
            if (v < s.size() && s[v] == '=') {
                v = skip_html_space(s, v + 1);
                if (v >= s.size()) {
                    return std::string_view::npos;
                }
                if (s[v] == '"' || s[v] == '\'') {
                    size_t e = s.find(s[v], v + 1);
                    if (e == std::string_view::npos) {
                        return std::string_view::npos;
                    }
                    j = e + 1;
                } else {
                    size_t e = v;
                    while (e < s.size() && !std::strchr(" \t\n\r\f\"'=<>`", s[e])) {
                        ++e;
                    }
                    if (e == v) {
                        return std::string_view::npos;
                    }
                    j = e;
                }
            }
        }
    }

    size_t scan_close_tag(std::string_view s, size_t i) noexcept {
        size_t j = i + 2;
        if (i + 1 >= s.size() || s[i + 1] != '/' || j >= s.size() || !is_ascii_alpha(s[j])) {
            return std::string_view::npos;
        }
        while (j < s.size() && (is_ascii_alnum(s[j]) || s[j] == '-')) {
            ++j;
        }
        j = skip_html_space(s, j);
        return j < s.size() && s[j] == '>' ? j + 1 : std::string_view::npos;
    }

    size_t scan_raw_html(std::string_view s, size_t i) noexcept {
        if (i + 1 >= s.size()) {
            return std::string_view::npos;
        }
        char c = s[i + 1];
        if (is_ascii_alpha(c)) {
            return scan_open_tag(s, i);
        }
        if (c == '/') {
            return scan_close_tag(s, i);
        }
        if (c == '?') {
            size_t e = s.find("?>", i + 2);
            return e == std::string_view::npos ? e : e + 2;
        }
        if (c != '!') {
            return std::string_view::npos;
        }
        if (s.substr(i, 4) == "<!--") {
            if (s.substr(i + 4, 1) == ">") {
                return i + 5;
            }
            if (s.substr(i + 4, 2) == "->") {
                return i + 6;
            }
            size_t e = s.find("-->", i + 4);
            return e == std::string_view::npos ? e : e + 3;
        }
        if (s.substr(i, 9) == "<![CDATA[") {
            size_t e = s.find("]]>", i + 9);
            return e == std::string_view::npos ? e : e + 3;
        }
        if (i + 2 < s.size() && is_ascii_alpha(s[i + 2])) {
            size_t e = s.find('>', i + 2);
            return e == std::string_view::npos ? e : e + 1;
        }
        return std::string_view::npos;
    }

    std::vector<std::string> table_cells(std::string_view row) {
        size_t b = 0, e = row.size();
        while (b < e && is_space_tab(row[b])) {
            ++b;
        }
        while (e > b && is_space_tab(row[e - 1])) {
            --e;
        }
        if (b < e && row[b] == '|') {
            ++b;
        }
        if (e > b && row[e - 1] == '|' && !(e - 1 > b && row[e - 2] == '\\')) {
            --e;
        }
        std::vector<std::string> cells;
        std::string cell;
        for (size_t i = b; i < e; ++i) {
            if (row[i] == '\\' && i + 1 < e && row[i + 1] == '|') {
                cell.push_back('|');
                ++i;
            } else if (row[i] == '|') {
                cells.push_back(std::move(cell));
                cell.clear();
            } else {
                cell.push_back(row[i]);
            }
        }
        cells.push_back(std::move(cell));
        for (std::string& c : cells) {
            size_t x = 0, y = c.size();
            while (x < y && is_space_tab(c[x])) {
                ++x;
            }
            while (y > x && is_space_tab(c[y - 1])) {
                --y;
            }
            c = c.substr(x, y - x);
        }
        return cells;
    }

    std::vector<markdown_align> delimiter_row(std::string_view row) {
        if (row.find('|') == std::string_view::npos) {
            return {};
        }
        std::vector<markdown_align> out;
        for (const std::string& c : table_cells(row)) {
            if (c.empty()) {
                return {};
            }
            size_t i = 0, n = c.size();
            bool left = c[0] == ':', right = c[n - 1] == ':';
            if (left) {
                ++i;
            }
            if (right && n > (left ? 1u : 0u)) {
                --n;
            }
            if (i >= n) {
                return {};
            }
            for (size_t k = i; k < n; ++k) {
                if (c[k] != '-') {
                    return {};
                }
            }
            out.push_back(left && right ? markdown_align::center
                          : left        ? markdown_align::left
                          : right       ? markdown_align::right
                                        : markdown_align::none);
        }
        return out;
    }

    namespace {
        // the bounds table_cells reads a row within: its white space at both
        // ends and its outer pipes left out
        std::pair<size_t, size_t> row_bounds(std::string_view row) noexcept {
            size_t b = 0, e = row.size();
            while (b < e && is_space_tab(row[b])) {
                ++b;
            }
            while (e > b && is_space_tab(row[e - 1])) {
                --e;
            }
            if (b < e && row[b] == '|') {
                ++b;
            }
            if (e > b && row[e - 1] == '|' && !(e - 1 > b && row[e - 2] == '\\')) {
                --e;
            }
            return {b, e};
        }
    }

    size_t table_cell_count(std::string_view row) noexcept {
        auto [b, e] = row_bounds(row);
        size_t n = 1;
        for (size_t i = b; i < e; ++i) {
            if (row[i] == '\\' && i + 1 < e && row[i + 1] == '|') {
                ++i;
            } else if (row[i] == '|') {
                ++n;
            }
        }
        return n;
    }

    size_t delimiter_columns(std::string_view row) noexcept {
        if (row.find('|') == std::string_view::npos) {
            return 0;
        }
        auto [b, e] = row_bounds(row);
        size_t n = 0, i = b;
        for (;;) {
            // a cell: white space, ':'?, '-'+, ':'?, white space, then '|' or the end
            while (i < e && is_space_tab(row[i])) {
                ++i;
            }
            if (i < e && row[i] == ':') {
                ++i;
            }
            const size_t dashes = i;
            while (i < e && row[i] == '-') {
                ++i;
            }
            if (i == dashes) {
                return 0;
            }
            if (i < e && row[i] == ':') {
                ++i;
            }
            while (i < e && is_space_tab(row[i])) {
                ++i;
            }
            ++n;
            if (i == e) {
                return n;
            }
            if (row[i] != '|') {
                return 0;
            }
            ++i;
        }
    }

    void Blocks::run(std::string_view text, size_t size) {
        // the cells a table's rows may be padded with, in all: a row
        // shorter than the header takes empty cells, so that a header of
        // thousands of columns over lines of one character would make
        // columns × lines nodes; past it the table ends and the row is a
        // paragraph. A padded cell costs about 300 bytes (its arena node and
        // leaf, about 150, and its managed node in the document, about 150),
        // so the allowance is an eighth of a cell a byte past PadCellsFloor:
        // the cells stay within the parse's 64 bytes a byte and 1 MB
        // (cmark-gfm's max(size, 2^19) let a 4 KB text make 94 MB)
        pad_left = size / 8 + PadCellsFloor;
        // the lines, their ends found 64 bytes a step by one scanner over the
        // whole text (a search per line paid its setup every few bytes)
        namespace ts = sgcl::detail::text_simd;
        auto split = [&](auto ends) {
            const char* d = text.data();
            size_t i = 0;
            while (i < text.size()) {
                size_t e = size_t(ends.next() - d);
                line(text.substr(i, e - i));
                if (e < text.size() && text[e] == '\r' && e + 1 < text.size() && text[e + 1] == '\n') {
                    ++e;
                    ends.skip_to(d + e + 1);
                }
                i = e + 1;
            }
        };
        const char* const begin = text.data();
        const char* const end = begin + text.size();
        if (text.find('\r') == std::string_view::npos) {
            split(ts::block_scanner(begin, end, ts::small_set('\n')));
        } else {
            split(ts::block_scanner(begin, end, ts::small_set('\n', '\r')));
        }
        while (tip >= 0) {
            int p = t[tip].parent;
            finalize(tip);
            tip = p;
        }
    }

    auto Blocks::st(int n) -> BlockState& {
        Node& x = t[n];
        if (x.state < 0) {
            x.state = int(states.size());
            states.emplace_back();
        }
        return states[size_t(x.state)];
    }

    void Blocks::find_nonspace() {
        size_t i = offset, col = column;
        if (partial_tab && i < ln.size() && ln[i] == '\t') {
            col += 4 - col % 4;
            ++i;
        }
        while (i < ln.size()) {
            if (ln[i] == ' ') {
                ++col;
            } else if (ln[i] == '\t') {
                col += 4 - col % 4;
            } else {
                break;
            }
            ++i;
        }
        first_nonspace = i;
        first_nonspace_column = col;
        indent = col - column;
        blank = i >= ln.size();
    }

    void Blocks::advance(size_t count, bool columns) {
        while (count > 0 && offset < ln.size()) {
            if (ln[offset] == '\t') {
                size_t to_tab = 4 - column % 4;
                if (columns) {
                    partial_tab = to_tab > count;
                    size_t n = std::min(to_tab, count);
                    column += n;
                    offset += partial_tab ? 0 : 1;
                    count -= n;
                } else {
                    partial_tab = false;
                    column += to_tab;
                    ++offset;
                    --count;
                }
            } else {
                partial_tab = false;
                ++offset;
                ++column;
                --count;
            }
        }
    }

    void Blocks::advance_to_nonspace() {
        if (first_nonspace > offset || partial_tab) {
            partial_tab = false;
            offset = first_nonspace;
            column = first_nonspace_column;
        }
    }

    void Blocks::add_line(int b) {
        if (partial_tab) {
            ++offset;
            t.raw_append(b, std::string_view("    ", 4 - column % 4));
            partial_tab = false;
        }
        if (offset < ln.size()) {
            t.raw_append(b, ln.substr(offset));
        }
        t.raw_append(b, "\n");
    }

    void Blocks::close_unmatched() {
        if (!unmatched_closed) {
            while (tip != last_matched) {
                int p = t[tip].parent;
                finalize(tip);
                tip = p;
            }
            unmatched_closed = true;
        }
    }

    int Blocks::add_child(int parent, Kind k) {
        close_unmatched();
        while (!can_contain(t[parent].k, k)) {
            int up = t[parent].parent;
            finalize(parent);
            parent = up;
        }
        int n = t.make(k);
        t.append_child(parent, n);
        if (k == Kind::paragraph || k == Kind::heading) {
            leaves.push_back(n);
        }
        if (t[parent].k == Kind::item) {
            ++st(parent).visible;
        }
        st(n).start_line = line_no;
        st(n).end_line = line_no;
        tip = n;
        return n;
    }

    bool Blocks::atx_heading(int& container) {
        size_t i = first_nonspace;
        int level = 0;
        while (peek(i) == '#' && level < 7) {
            ++level;
            ++i;
        }
        if (level == 0 || level > 6 || (i < ln.size() && !is_space_tab(ln[i]))) {
            return false;
        }
        std::string_view rest = ln.substr(std::min(i, ln.size()));
        size_t b = 0, e = rest.size();
        while (b < e && is_space_tab(rest[b])) {
            ++b;
        }
        while (e > b && is_space_tab(rest[e - 1])) {
            --e;
        }
        // a closing sequence: #s after white space (or the whole rest)
        size_t h = e;
        while (h > b && rest[h - 1] == '#') {
            --h;
        }
        if (h < e && (h == b || is_space_tab(rest[h - 1]))) {
            e = h;
            while (e > b && is_space_tab(rest[e - 1])) {
                --e;
            }
        }
        int n = add_child(container, Kind::heading);
        t[n].level = level;
        t.raw_set(n, rest.substr(b, e - b));
        close_leaf(n);
        container = n;
        return true;
    }

    bool Blocks::fence_start(int& container) {
        char c = peek(first_nonspace);
        if (c != '`' && c != '~') {
            return false;
        }
        size_t i = first_nonspace;
        while (peek(i) == c) {
            ++i;
        }
        size_t len = i - first_nonspace;
        if (len < 3) {
            return false;
        }
        std::string_view info = ln.substr(i);
        if (c == '`' && info.find('`') != std::string_view::npos) {
            return false;
        }
        size_t b = 0, e = info.size();
        while (b < e && is_space_tab(info[b])) {
            ++b;
        }
        while (e > b && is_space_tab(info[e - 1])) {
            --e;
        }
        int n = add_child(container, Kind::code_block);
        st(n).fenced = true;
        st(n).fence_char = c;
        st(n).fence_length = int(len);
        st(n).fence_offset = int(first_nonspace_column - column);
        t.ex(n).info = unescape(info.substr(b, e - b));
        offset = ln.size();
        container = n;
        return true;
    }

    int Blocks::html_start(bool interrupts_paragraph) const {
        size_t i = first_nonspace;
        if (peek(i) != '<') {
            return 0;
        }
        for (std::string_view tag : {"script", "pre", "style", "textarea"}) {
            if (starts_with_ci(ln, i + 1, tag)) {
                char after = peek(i + 1 + tag.size());
                if (after == '\0' || after == ' ' || after == '\t' || after == '>') {
                    return 1;
                }
            }
        }
        if (ln.substr(i, 4) == "<!--") {
            return 2;
        }
        if (ln.substr(i, 2) == "<?") {
            return 3;
        }
        if (ln.substr(i, 9) == "<![CDATA[") {
            return 5;
        }
        if (ln.substr(i, 2) == "<!" && is_ascii_alpha(peek(i + 2))) {
            return 4;
        }
        size_t j = i + 1 + (peek(i + 1) == '/' ? 1 : 0);
        size_t k = j;
        while (k < ln.size() && (is_ascii_alnum(ln[k]) || ln[k] == '-')) {
            ++k;
        }
        if (k > j && is_ascii_alpha(ln[j]) && block_tag(ln.substr(j, k - j))) {
            char after = peek(k);
            if (after == '\0' || after == ' ' || after == '\t' || after == '>' ||
                (after == '/' && peek(k + 1) == '>')) {
                return 6;
            }
        }
        if (!interrupts_paragraph) {
            size_t end = peek(i + 1) == '/' ? scan_close_tag(ln, i) : scan_open_tag(ln, i);
            if (end != std::string_view::npos) {
                std::string name;
                for (char x : ln.substr(j, k - j)) {
                    name.push_back(ascii_lower(x));
                }
                bool raw = name == "script" || name == "style" || name == "pre" || name == "textarea";
                size_t r = end;
                while (r < ln.size() && is_space_tab(ln[r])) {
                    ++r;
                }
                if (r >= ln.size() && !raw) {
                    return 7;
                }
            }
        }
        return 0;
    }

    bool Blocks::html_ends(int type, std::string_view s) {
        switch (type) {
            case 1:
                for (std::string_view tag : {"</script>", "</pre>", "</style>", "</textarea>"}) {
                    for (size_t i = 0; i + tag.size() <= s.size(); ++i) {
                        if (starts_with_ci(s, i, tag)) {
                            return true;
                        }
                    }
                }
                return false;
            case 2:
                return s.find("-->") != std::string_view::npos;
            case 3:
                return s.find("?>") != std::string_view::npos;
            case 4:
                return s.find('>') != std::string_view::npos;
            case 5:
                return s.find("]]>") != std::string_view::npos;
            default:
                return false;
        }
    }

    int Blocks::setext_level() const {
        char c = peek(first_nonspace);
        if (c != '=' && c != '-') {
            return 0;
        }
        size_t i = first_nonspace;
        while (peek(i) == c) {
            ++i;
        }
        while (i < ln.size() && is_space_tab(ln[i])) {
            ++i;
        }
        return i >= ln.size() ? (c == '=' ? 1 : 2) : 0;
    }

    bool Blocks::thematic_break() {
        char c = peek(first_nonspace);
        if (c != '*' && c != '-' && c != '_') {
            return false;
        }
        // the line's end of one character and white space, found once a
        // line: a line of nested markers ("- - - … a") asks at each of them
        if (uniform_line != line_no) {
            uniform_line = line_no;
            size_t e = ln.size();
            char u = 0;
            while (e > 0) {
                char x = ln[e - 1];
                if (is_space_tab(x)) {
                    --e;
                } else if (u == 0 || x == u) {
                    u = x;
                    --e;
                } else {
                    break;
                }
            }
            uniform_from = e;
            uniform_char = u;
        }
        if (first_nonspace < uniform_from || c != uniform_char) {
            return false;
        }
        int count = 0;
        for (size_t i = first_nonspace; i < ln.size(); ++i) {
            if (ln[i] == c) {
                ++count;
            } else if (!is_space_tab(ln[i])) {
                return false;
            }
        }
        return count >= 3;
    }

    bool Blocks::list_item(int& container, bool interrupts_paragraph) {
        size_t i = first_nonspace;
        char c = peek(i);
        bool ordered = false;
        int start = 1;
        char marker;
        if (c == '-' || c == '+' || c == '*') {
            marker = c;
            ++i;
        } else if (is_ascii_digit(c)) {
            size_t d = i;
            long v = 0;
            while (is_ascii_digit(peek(i)) && i - d < 9) {
                v = v * 10 + (peek(i) - '0');
                ++i;
            }
            if (is_ascii_digit(peek(i)) || (peek(i) != '.' && peek(i) != ')')) {
                return false;
            }
            marker = peek(i);
            ++i;
            ordered = true;
            start = int(v);
        } else {
            return false;
        }
        if (i < ln.size() && !is_space_tab(ln[i])) {
            return false;
        }
        // what follows the marker
        size_t j = i;
        while (j < ln.size() && is_space_tab(ln[j])) {
            ++j;
        }
        bool empty = j >= ln.size();
        if (interrupts_paragraph && (empty || (ordered && start != 1))) {
            return false;
        }
        int marker_offset = int(indent);
        size_t width = i - first_nonspace;
        advance_to_nonspace();
        advance(width, false);
        // the spaces after the marker, in columns
        size_t col0 = column;
        size_t spaces = 0;
        {
            size_t k = offset, col = column;
            while (k < ln.size() && is_space_tab(ln[k]) && col - col0 <= 4) {
                col += ln[k] == '\t' ? 4 - col % 4 : 1;
                ++k;
            }
            spaces = col - col0;
        }
        int padding;
        if (empty) {
            padding = int(width) + 1;
        } else if (spaces >= 5) {
            padding = int(width) + 1;
            advance(1, true);
        } else {
            padding = int(width + spaces);
            advance(spaces, true);
        }
        // a list of the same type, or a new one
        if (!(t[container].k == Kind::list && t[container].ordered == ordered && t[container].marker == marker)) {
            container = add_child(container, Kind::list);
            t[container].ordered = ordered;
            t[container].marker = marker;
            t[container].start = start;
        }
        container = add_child(container, Kind::item);
        st(container).marker_offset = marker_offset;
        st(container).padding = padding;
        st(container).item_blank_start = empty;
        marked = container;
        return true;
    }

    void Blocks::line(std::string_view text) {
        ++line_no;
        ln = text;
        offset = column = 0;
        partial_tab = false;
        unmatched_closed = false;
        marked = -1;
        int container = doc;
        bool all_matched = true;
        bool fence_opened = false;
        // 1. the open blocks that go on
        int child;
        while ((child = t[container].last) >= 0 && t[child].open) {
            container = child;
            find_nonspace();
            Node& b = t[container];
            bool goes_on = true;
            switch (b.k) {
                case Kind::block_quote:
                    if (indent <= 3 && peek(first_nonspace) == '>') {
                        advance_to_nonspace();
                        advance(1, false);
                        if (offset < ln.size() && is_space_tab(ln[offset])) {
                            advance(1, true);
                        }
                        marked = container;
                    } else {
                        goes_on = false;
                    }
                    break;
                case Kind::item:
                    if (indent >= size_t(st(container).marker_offset + st(container).padding)) {
                        advance(size_t(st(container).marker_offset + st(container).padding), true);
                    } else if (blank && has_content(container)) {
                        advance_to_nonspace();
                    } else {
                        goes_on = false;
                    }
                    break;
                case Kind::code_block:
                    if (st(container).fenced) {
                        if (!blank && indent <= 3 && peek(first_nonspace) == st(container).fence_char) {
                            size_t i = first_nonspace;
                            while (peek(i) == st(container).fence_char) {
                                ++i;
                            }
                            size_t len = i - first_nonspace;
                            while (i < ln.size() && is_space_tab(ln[i])) {
                                ++i;
                            }
                            if (len >= size_t(st(container).fence_length) && i >= ln.size()) {
                                // the closing fence: the block ends with this line
                                last_matched = container;
                                mark_lines(container);
                                close_unmatched_from(container);
                                finalize(container);
                                tip = t[container].parent;
                                return;
                            }
                        }
                        size_t skip = size_t(st(container).fence_offset);
                        while (skip > 0 && offset < ln.size() && is_space_tab(ln[offset])) {
                            size_t before = column;
                            advance(1, true);
                            skip -= std::min(skip, column - before);
                        }
                    } else if (indent >= 4) {
                        advance(4, true);
                    } else if (blank) {
                        advance_to_nonspace();
                    } else {
                        goes_on = false;
                    }
                    break;
                case Kind::html_block:
                    goes_on = !(blank && st(container).html_type >= 6);
                    break;
                case Kind::paragraph:
                case Kind::table:
                    goes_on = !blank;
                    break;
                case Kind::list:
                    break;   // its items decide
                default:
                    goes_on = false;
            }
            if (!goes_on) {
                container = t[container].parent;
                all_matched = false;
                break;
            }
        }
        last_matched = container;
        bool maybe_lazy = t[tip].k == Kind::paragraph;
        // 2. new blocks
        while (t[container].k != Kind::code_block && t[container].k != Kind::html_block) {
            find_nonspace();
            bool indented = indent >= 4;
            char c = peek(first_nonspace);
            bool in_paragraph = t[container].k == Kind::paragraph;
            if (!indented && c == '>') {
                advance_to_nonspace();
                advance(1, false);
                if (offset < ln.size() && is_space_tab(ln[offset])) {
                    advance(1, true);
                }
                container = add_child(container, Kind::block_quote);
                marked = container;
                continue;
            }
            if (!indented && c == '#' && atx_heading(container)) {
                break;
            }
            if (!indented && (c == '`' || c == '~') && fence_start(container)) {
                fence_opened = true;
                break;
            }
            if (!indented && c == '<') {
                int type = html_start(in_paragraph || (maybe_lazy && !all_matched));
                if (type) {
                    container = add_child(container, Kind::html_block);
                    st(container).html_type = type;
                    break;
                }
            }
            if (!indented && in_paragraph && (c == '=' || c == '-')) {
                int level = setext_level();
                if (level) {
                    // the definitions first: a paragraph of only them is no heading
                    size_t used = take_definitions(t.literal(container), refs);
                    t.trim(container, used, 0);
                    if (t[container].lit_len > 0) {
                        close_unmatched();
                        t[container].k = Kind::heading;
                        t[container].level = level;
                        std::string_view lit = t.literal(container);
                        size_t back = 0;
                        while (back < lit.size() && (lit[lit.size() - 1 - back] == '\n' ||
                                                     is_space_tab(lit[lit.size() - 1 - back]))) {
                            ++back;
                        }
                        t.trim(container, 0, back);
                        st(container).end_line = line_no;
                        mark_lines(container);
                        finalize(container);   // a heading: closed, its last line given to its parent
                        tip = t[container].parent;
                        return;
                    }
                }
            }
            // a '-' and white space: a list item, which interrupts the
            // paragraph before any table (cmark-gfm alike, "foo", "a|b",
            // "- | -"); no other block start reads as a delimiter row
            const bool bullet = c == '-' && first_nonspace + 1 < ln.size() && is_space_tab(ln[first_nonspace + 1]);
            if (!indented && in_paragraph && o.tables && (c == '|' || c == ':' || c == '-') && !bullet &&
                !st(container).table_refused) {
                // a delimiter row under the paragraph's last line, its header
                // of as many cells: the table starts with that line, and the
                // lines before it stay the paragraph (4.10 is silent; cmark-gfm
                // and GitHub's renderer let a table interrupt a paragraph);
                // one whose header has another count leaves the paragraph to
                // the end without a table, as cmark-gfm does. The row is read
                // first, the header's line only under one: each line is read
                // as a row once and as a header once, both counted without
                // allocating before any cell is made
                const std::string_view row = ln.substr(first_nonspace);
                if (const size_t columns = delimiter_columns(row)) {
                    std::string_view lit = t.literal(container);   // its lines, each ended by '\n'
                    size_t from = lit.size() >= 2 ? lit.rfind('\n', lit.size() - 2) : std::string_view::npos;
                    from = from == std::string_view::npos ? 0 : from + 1;
                    const std::string_view header = lit.substr(from, lit.size() - 1 - from);
                    // a header of a pipe alone (and white space) holds no
                    // cell where the table would interrupt the paragraph,
                    // as cmark-gfm reads it: the paragraph is refused; as
                    // the paragraph's only line it stays the one cell it was.
                    // After the pipe a vertical tab and a form feed count as
                    // white space too, before it only a space and a tab
                    // (cmark-gfm both)
                    const size_t first = header.find_first_not_of(" \t");
                    const bool lone_pipe = first != std::string_view::npos && header[first] == '|' &&
                                           header.find_first_not_of(" \t\v\f", first + 1) == std::string_view::npos;
                    if ((from == 0 || !lone_pipe) && table_cell_count(header) == columns) {
                        auto aligns = delimiter_row(row);
                        std::vector<std::string> head = table_cells(header);
                        close_unmatched();
                        int table = container;
                        if (from > 0) {
                            // the paragraph keeps the lines before the header's
                            // and closes with the line before it; the table is
                            // its next sibling, from the header's line
                            int parent = t[container].parent;
                            t.trim(container, 0, lit.size() - from);
                            st(container).end_line = line_no - 2;
                            finalize(container);
                            tip = parent;
                            table = add_child(parent, Kind::table);
                            st(table).start_line = line_no - 1;
                        } else {
                            Node& p = t[container];
                            p.k = Kind::table;
                            p.lit_len = 0;
                        }
                        st(table).aligns = int(table_aligns.size());
                        table_aligns.push_back(std::move(aligns));
                        add_row(table, head, true);
                        mark_lines(table);
                        return;
                    }
                    st(container).table_refused = true;
                }
            }
            if (!indented && thematic_break()) {
                int n = add_child(container, Kind::thematic_break);
                close_leaf(n);
                container = n;
                break;
            }
            if (!indented && (c == '-' || c == '+' || c == '*' || is_ascii_digit(c)) &&
                list_item(container, in_paragraph)) {
                continue;
            }
            if (indented && !maybe_lazy && !blank) {
                advance(4, true);
                container = add_child(container, Kind::code_block);
                break;
            }
            break;
        }
        // 3. the rest of the line
        find_nonspace();
        if (!unmatched_closed && !all_matched && !blank && t[tip].k == Kind::paragraph && container == last_matched) {
            // a lazy continuation line
            advance_to_nonspace();
            add_line(tip);
            mark_lines(tip);
            return;
        }
        close_unmatched();
        Node& b = t[container];
        if (fence_opened) {
            mark_lines(container);
        } else if (b.k == Kind::code_block || b.k == Kind::html_block) {
            add_line(container);
            if (!blank || (b.k == Kind::code_block && st(container).fenced)) {
                mark_lines(container);
            }
            if (b.k == Kind::html_block && html_ends(st(container).html_type, ln.substr(std::min(offset, ln.size())))) {
                close_leaf(container);
            }
        } else if (blank) {
            if (marked >= 0) {
                mark_lines(marked);
            }
        } else if (b.k == Kind::heading || b.k == Kind::thematic_break) {
            mark_lines(container);
        } else if (b.k == Kind::paragraph) {
            advance_to_nonspace();
            add_line(container);
            mark_lines(container);
        } else if (b.k == Kind::table) {
            std::vector<std::string> cells = table_cells(ln.substr(first_nonspace));
            size_t columns = table_aligns[size_t(st(container).aligns)].size();
            size_t pad = cells.size() < columns ? columns - cells.size() : 0;
            if (pad <= pad_left) {
                pad_left -= pad;
                add_row(container, std::move(cells), false);
                mark_lines(container);
            } else {
                // the padding spent: the table ends, the line starts a paragraph
                int parent = t[container].parent;
                finalize(container);
                tip = parent;
                advance_to_nonspace();
                int n = add_child(parent, Kind::paragraph);
                add_line(n);
                mark_lines(n);
            }
        } else {
            advance_to_nonspace();
            int n = add_child(container, Kind::paragraph);
            add_line(n);
            mark_lines(n);
        }
    }

    void Blocks::close_unmatched_from(int keep) {
        while (tip != keep && tip >= 0) {
            int p = t[tip].parent;
            finalize(tip);
            tip = p;
        }
        unmatched_closed = true;
    }

    void Blocks::add_row(int table, std::vector<std::string> cells, bool head) {
        const std::vector<markdown_align>& aligns = table_aligns[size_t(st(table).aligns)];
        size_t n = aligns.size();
        cells.resize(n);
        int row = t.make(Kind::table_row);
        t.append_child(table, row);
        st(row).start_line = st(row).end_line = line_no;
        t[row].open = false;
        t[row].level = head ? 1 : 0;   // the header row
        for (size_t k = 0; k < n; ++k) {
            int cell = t.make(Kind::table_cell);
            t.append_child(row, cell);
            t[cell].align = aligns[k];
            t.raw_set(cell, cells[k]);
            leaves.push_back(cell);
            t[cell].open = false;
            t[cell].level = head ? 1 : 0;
        }
    }

    void Blocks::finalize(int b) {
        if (!t[b].open) {
            return;
        }
        t[b].open = false;
        if (int p = t[b].parent; p >= 0) {
            // the last line of a block is its parent's too (mark_lines);
            // the children close before their parent
            int end = st(b).end_line;
            BlockState& ps = st(p);
            ps.end_line = std::max(ps.end_line, end);
        }
        Node& n = t[b];
        switch (n.k) {
            case Kind::paragraph: {
                size_t used = take_definitions(t.literal(b), refs);
                t.trim(b, used, 0);
                if (t.literal(b).find_first_not_of(" \t\n") == std::string_view::npos) {
                    // only definitions: gone, once the lists around know a block stood here
                    n.hidden = true;
                    if (n.parent >= 0 && t[n.parent].k == Kind::item) {
                        --st(n.parent).visible;
                    }
                }
                break;
            }
            case Kind::code_block:
                if (!st(b).fenced) {
                    // trailing blank lines are not the code's
                    std::string_view c = t.literal(b);
                    size_t keep = c.size();
                    while (keep > 0) {
                        size_t begin = keep >= 2 ? c.rfind('\n', keep - 2) : std::string::npos;
                        begin = begin == std::string::npos ? 0 : begin + 1;
                        bool white = true;
                        for (size_t x = begin; x + 1 < keep && white; ++x) {
                            white = is_space_tab(c[x]);
                        }
                        if (!white) {
                            break;
                        }
                        keep = begin;
                    }
                    t.trim(b, 0, c.size() - keep);
                }
                break;
            case Kind::list: {
                bool tight = true;
                for (int item = n.first; item >= 0 && tight; item = t[item].next) {
                    if (t[item].next >= 0 && st(t[item].next).start_line > st(item).end_line + 1) {
                        tight = false;
                    }
                    for (int c = t[item].first; c >= 0 && tight; c = t[c].next) {
                        if (t[c].next >= 0 && st(t[c].next).start_line > st(c).end_line + 1) {
                            tight = false;
                        }
                    }
                }
                t[b].tight = tight;
                break;
            }
            default:
                break;
        }
    }

    void Inlines::parse(int leaf, std::string_view text) {
        parent = leaf;
        s = text;
        pos = 0;
        delims.clear();
        top = -1;
        brackets.clear();
        inactive_below = 0;
        domains = DomainRun{};
        run_end = 0;
        runs_read = false;
        runs_short.clear();
        runs_long.clear();
        for (bool& k : html_end_known) {
            k = false;
        }
        while (pos < s.size()) {
            step();
        }
        process_emphasis(-1);
        tidy(leaf);
    }

    int Inlines::special_text(std::string_view x) {
        int n = add(Kind::text);
        t.raw_slice(n, x);
        t[n].marker = 1;
        return n;
    }

    void Inlines::step() {
        char c = s[pos];
        switch (c) {
            case '\n':
                newline();
                return;
            case '\\':
                if (pos + 1 < s.size() && s[pos + 1] == '\n') {
                    add(Kind::line_break);
                    pos += 2;
                    skip_line_start();
                } else if (pos + 1 < s.size() && is_ascii_punct(s[pos + 1])) {
                    text(s.substr(pos + 1, 1));
                    pos += 2;
                } else {
                    text("\\");
                    ++pos;
                }
                return;
            case '`':
                code_span();
                return;
            case '*':
            case '_':
                delimiter_run(c);
                return;
            case '~':
                if (o.strikethrough) {
                    delimiter_run(c);
                    return;
                }
                break;
            case '[': {
                int n = special_text(s.substr(pos, 1));
                brackets.push_back(Bracket{n, top, pos + 1, false});
                ++pos;
                return;
            }
            case '!':
                if (pos + 1 < s.size() && s[pos + 1] == '[') {
                    int n = special_text(s.substr(pos, 2));
                    brackets.push_back(Bracket{n, top, pos + 2, true});
                    pos += 2;
                    return;
                }
                text("!");
                ++pos;
                return;
            case ']':
                close_bracket();
                return;
            case '<':
                angle();
                return;
            case '&': {
                std::string out;
                size_t n = entity(s, pos, out);
                if (n) {
                    text(out);
                    pos += n;
                } else {
                    text("&");
                    ++pos;
                }
                return;
            }
            default:
                break;
        }
        size_t e = pos + 1;
        if (pos < run_end) {
            e = run_end;   // the rest of the run a link was made in, scanned then
        } else if (e < s.size()) {
            // the plain run, sixteen bytes a step through the class's nibble tables
            e = size_t(sgcl::detail::text_simd::find_in_class(s.data() + e, s.data() + s.size(), specials) - s.data());
        }
        if (o.autolinks && brackets.empty() && extended_autolink(e)) {
            run_end = e;
            return;
        }
        text(s.substr(pos, e - pos));
        pos = e;
    }

    void Inlines::newline() {
        ++pos;
        bool hard = false;
        int last = t[parent].last;
        if (last >= 0 && t[last].k == Kind::text && t[last].marker == 0) {
            std::string_view l = t.literal(last);
            size_t spaces = 0;
            while (spaces < l.size() && l[l.size() - 1 - spaces] == ' ') {
                ++spaces;
            }
            hard = spaces >= 2;
            t.trim(last, 0, spaces);
        }
        add(hard ? Kind::line_break : Kind::soft_break);
        skip_line_start();
    }

    void Inlines::code_span() {
        size_t start = pos;
        while (pos < s.size() && s[pos] == '`') {
            ++pos;
        }
        size_t n = pos - start;
        // after the first opening run without a closer, every run is
        // answered from the runs read then; one with a closer is scanned
        // to it, and the scan is the code span's content, read once
        if (runs_read && !closer_after(n, pos)) {
            text(s.substr(start, n));
            return;
        }
        size_t i = pos;
        while (i < s.size()) {
            size_t j = s.find('`', i);
            if (j == std::string_view::npos) {
                break;
            }
            size_t k = j;
            while (k < s.size() && s[k] == '`') {
                ++k;
            }
            if (k - j == n) {
                std::string content(s.substr(pos, j - pos));
                for (char& c : content) {
                    if (c == '\n') {
                        c = ' ';
                    }
                }
                if (content.size() >= 2 && content.front() == ' ' && content.back() == ' ' &&
                    content.find_first_not_of(' ') != std::string::npos) {
                    content = content.substr(1, content.size() - 2);
                }
                int c = add(Kind::code);
                t.chars_set(c, content);
                pos = k;
                return;
            }
            i = k;
        }
        if (!runs_read) {
            read_runs(pos);
        }
        text(s.substr(start, n));
    }

    void Inlines::read_runs(size_t from) {
        runs_read = true;
        const size_t rest = s.size() - from;
        // the most distinct lengths the rest holds: 1 + 2 + … + k <= rest
        size_t k = 1;
        while ((k + 1) * (k + 2) / 2 <= rest) {
            ++k;
        }
        runs_short_max = k;
        runs_short.assign(k + 1, 0);
        for (size_t i = from; i < s.size();) {
            size_t j = s.find('`', i);
            if (j == std::string_view::npos) {
                break;
            }
            size_t e = j;
            while (e < s.size() && s[e] == '`') {
                ++e;
            }
            size_t length = e - j;
            if (length <= runs_short_max) {
                runs_short[length] = j + 1;
            } else {
                runs_long.emplace_back(length, j);
            }
            i = e;
        }
        std::sort(runs_long.begin(), runs_long.end());
    }

    bool Inlines::closer_after(size_t length, size_t at) const noexcept {
        if (length <= runs_short_max) {
            return runs_short[length] > at;   // the last start + 1 > at: a start at or after `at`
        }
        // the last pair of this length: the one before the first of a longer length
        auto it = std::lower_bound(runs_long.begin(), runs_long.end(), std::pair<size_t, size_t>(length + 1, 0));
        return it != runs_long.begin() && (it - 1)->first == length && (it - 1)->second >= at;
    }

    auto Inlines::before(size_t i) const -> char32_t {
        if (i == 0) {
            return U'\n';
        }
        return utf8::decode_last(s, i).first;
    }

    auto Inlines::after(size_t i) const -> char32_t {
        if (i >= s.size()) {
            return U'\n';
        }
        return utf8::decode(s, i).first;
    }

    void Inlines::delimiter_run(char c) {
        size_t start = pos;
        while (pos < s.size() && s[pos] == c) {
            ++pos;
        }
        int n = int(pos - start);
        if (c == '~' && n > 2) {
            text(s.substr(start, size_t(n)));
            return;
        }
        char32_t b = before(start), a = after(pos);
        bool space_b = is_unicode_space(b), space_a = is_unicode_space(a);
        bool punct_b = is_unicode_punct(b), punct_a = is_unicode_punct(a);
        bool left = !space_a && (!punct_a || space_b || punct_b);
        bool right = !space_b && (!punct_b || space_a || punct_a);
        bool can_open = left, can_close = right;
        if (c == '_') {
            can_open = left && (!right || punct_b);
            can_close = right && (!left || punct_a);
        }
        int node = special_text(s.substr(start, size_t(n)));
        if (!can_open && !can_close) {
            t[node].marker = 0;
            return;
        }
        delims.push_back(Delim{node, c, n, n, can_open, can_close, top, -1});
        int d = int(delims.size() - 1);
        if (top >= 0) {
            delims[size_t(top)].next = d;
        }
        top = d;
    }

    void Inlines::remove_delim(int d) {
        Delim& x = delims[size_t(d)];
        if (x.prev >= 0) {
            delims[size_t(x.prev)].next = x.next;
        }
        if (x.next >= 0) {
            delims[size_t(x.next)].prev = x.prev;
        }
        if (top == d) {
            top = x.prev;
        }
        t[x.node].marker = 0;
    }

    void Inlines::process_emphasis(int bottom) {
        int closer = top;
        if (closer < 0 || closer == bottom) {
            return;
        }
        while (delims[size_t(closer)].prev != bottom && delims[size_t(closer)].prev >= 0) {
            closer = delims[size_t(closer)].prev;
        }
        int openers_bottom[3][2][3];
        for (auto& a : openers_bottom) {
            for (auto& b : a) {
                for (int& c : b) {
                    c = bottom;
                }
            }
        }
        while (closer >= 0) {
            Delim& cl = delims[size_t(closer)];
            if (!cl.can_close) {
                closer = cl.next;
                continue;
            }
            int ci = char_index(cl.ch);
            int& ob = openers_bottom[ci][cl.can_open ? 1 : 0][cl.orig % 3];
            int opener = cl.prev;
            bool found = false;
            while (opener >= 0 && opener != bottom && opener != ob) {
                Delim& op = delims[size_t(opener)];
                if (op.ch == cl.ch && op.can_open) {
                    bool skip;
                    if (cl.ch == '~') {
                        skip = op.count != cl.count;
                    } else {
                        skip = (op.can_close || cl.can_open) && (op.orig + cl.orig) % 3 == 0 &&
                               !(op.orig % 3 == 0 && cl.orig % 3 == 0);
                    }
                    if (!skip) {
                        found = true;
                        break;
                    }
                }
                opener = op.prev;
            }
            if (!found) {
                ob = cl.prev;
                int next = cl.next;
                if (!cl.can_open) {
                    remove_delim(closer);
                }
                closer = next;
                continue;
            }
            Delim& op = delims[size_t(opener)];
            int use;
            Kind k;
            if (cl.ch == '~') {
                use = cl.count;
                k = Kind::strikethrough;
            } else {
                use = cl.count >= 2 && op.count >= 2 ? 2 : 1;
                k = use == 2 ? Kind::strong : Kind::emphasis;
            }
            int on = op.node, cn = cl.node;
            op.count -= use;
            cl.count -= use;
            t.trim(on, 0, size_t(use));
            t.trim(cn, size_t(use), 0);
            int e = t.make(k);
            t[e].open = false;
            for (int x = t[on].next; x != cn && x >= 0;) {
                int nx = t[x].next;
                t.unlink(x);
                t.append_child(e, x);
                x = nx;
            }
            t.insert_after(on, e);
            for (int d = delims[size_t(opener)].next; d != closer && d >= 0;) {
                int nd = delims[size_t(d)].next;
                remove_delim(d);
                d = nd;
            }
            if (delims[size_t(opener)].count == 0) {
                t.unlink(on);
                remove_delim(opener);
            }
            if (delims[size_t(closer)].count == 0) {
                int next = delims[size_t(closer)].next;
                t.unlink(cn);
                remove_delim(closer);
                closer = next;
            }
        }
        while (top >= 0 && top != bottom) {
            remove_delim(top);
        }
    }

    void Inlines::close_bracket() {
        size_t close_at = pos;
        ++pos;
        if (brackets.empty()) {
            text("]");
            return;
        }
        Bracket b = brackets.back();
        if (!b.image && brackets.size() - 1 < inactive_below) {
            pop_bracket();
            t[b.node].marker = 0;
            text("]");
            return;
        }
        std::string url, title;
        bool matched = false;
        size_t after_link = pos;
        if (pos < s.size() && s[pos] == '(') {
            bool nl;
            size_t i = skip_space_one_newline(s, pos + 1, nl);
            if (i < s.size() && s[i] == ')') {
                matched = true;
                after_link = i + 1;
            } else {
                size_t d = scan_destination(s, i, url);
                if (d != std::string_view::npos) {
                    size_t j = skip_space_one_newline(s, d, nl);
                    if (j < s.size() && s[j] == ')') {
                        matched = true;
                        after_link = j + 1;
                    } else if (j > d && j < s.size()) {
                        size_t te = scan_title(s, j, title);
                        if (te != std::string_view::npos) {
                            size_t k = skip_space_one_newline(s, te, nl);
                            if (k < s.size() && s[k] == ')') {
                                matched = true;
                                after_link = k + 1;
                            }
                        }
                    }
                }
            }
            if (!matched) {
                url.clear();
                title.clear();
            }
        }
        if (!matched && !refs.empty()) {
            std::string key;
            size_t label_end = pos < s.size() && s[pos] == '[' ? scan_label(s, pos) : std::string_view::npos;
            bool collapsed = pos + 1 < s.size() && s[pos] == '[' && s[pos + 1] == ']';
            if (label_end != std::string_view::npos) {
                key = label_key(s.substr(pos + 1, label_end - pos - 2));
                after_link = label_end;
            } else {
                std::string_view inner = s.substr(b.after, close_at - b.after);
                if (inner.size() <= 999) {
                    std::string bracketed = "[" + std::string(inner) + "]";
                    if (scan_label(bracketed, 0) == bracketed.size()) {
                        key = label_key(inner);
                    }
                }
                after_link = collapsed ? pos + 2 : pos;
            }
            if (!key.empty()) {
                auto it = refs.find(key);
                // each use copies the destination and the title: past the
                // budget a reference is not found and its text stays text,
                // so that [x] a hundred thousand times over a destination of
                // a megabyte cannot make 100 GB
                size_t cost = it == refs.end() ? 0 : it->second.url.size() + it->second.title.size();
                if (it != refs.end() && cost <= expand_left) {
                    expand_left -= cost;
                    url = it->second.url;
                    title = it->second.title;
                    matched = true;
                }
            }
        }
        if (!matched) {
            pop_bracket();
            t[b.node].marker = 0;
            text("]");
            return;
        }
        int link = t.make(b.image ? Kind::image : Kind::link);
        t[link].open = false;
        if (!url.empty() || !title.empty()) {
            Extra& x = t.ex(link);
            x.url = std::move(url);
            x.title = std::move(title);
        }
        for (int x = t[b.node].next; x >= 0;) {
            int nx = t[x].next;
            t.unlink(x);
            t.append_child(link, x);
            x = nx;
        }
        t.insert_after(b.node, link);
        process_emphasis(b.bottom);
        t.unlink(b.node);
        pop_bracket();
        if (!b.image) {
            inactive_below = brackets.size();   // the links' brackets before it made inactive
        }
        pos = after_link;
    }

    void Inlines::angle() {
        // an autolink: a scheme of 2 to 32 characters, or an e-mail address
        size_t i = pos + 1;
        if (i < s.size() && is_ascii_alpha(s[i])) {
            size_t j = i + 1;
            while (j < s.size() && (is_ascii_alnum(s[j]) || s[j] == '+' || s[j] == '.' || s[j] == '-')) {
                ++j;
            }
            if (j < s.size() && s[j] == ':' && j - i >= 2 && j - i <= 32) {
                size_t k = j + 1;
                while (k < s.size() && static_cast<unsigned char>(s[k]) > 0x20 && s[k] != '<' && s[k] != '>' &&
                       s[k] != 0x7F) {
                    ++k;
                }
                if (k < s.size() && s[k] == '>') {
                    int link = add(Kind::link);
                    t.ex(link).url.assign(s.substr(i, k - i));
                    int tx = t.make(Kind::text);
                    t[tx].open = false;
                    t.chars_set(tx, s.substr(i, k - i));
                    t.append_child(link, tx);
                    pos = k + 1;
                    return;
                }
            }
        }
        size_t e = email_autolink(i);
        if (e != std::string_view::npos) {
            int link = add(Kind::link);
            t.ex(link).url = "mailto:" + std::string(s.substr(i, e - i));
            int tx = t.make(Kind::text);
            t[tx].open = false;
            t.chars_set(tx, s.substr(i, e - i));
            t.append_child(link, tx);
            pos = e + 1;
            return;
        }
        size_t h = raw_html_at(pos);
        if (h != std::string_view::npos) {
            int n = add(Kind::html_inline);
            t.raw_slice(n, s.substr(pos, h - pos));
            pos = h;
            return;
        }
        text("<");
        ++pos;
    }

    size_t Inlines::find_end(int which, std::string_view what, size_t from) {
        if (!html_end_known[which] || (html_end[which] != std::string_view::npos && html_end[which] < from)) {
            html_end[which] = s.find(what, from);
            html_end_known[which] = true;
        }
        return html_end[which];
    }

    size_t Inlines::raw_html_at(size_t i) {
        if (i + 1 >= s.size()) {
            return std::string_view::npos;
        }
        char c = s[i + 1];
        if (c == '?') {
            size_t e = find_end(1, "?>", i + 2);
            return e == std::string_view::npos ? e : e + 2;
        }
        if (c == '!') {
            if (s.substr(i, 4) == "<!--") {
                if (s.substr(i + 4, 1) == ">") {
                    return i + 5;
                }
                if (s.substr(i + 4, 2) == "->") {
                    return i + 6;
                }
                size_t e = find_end(0, "-->", i + 4);
                return e == std::string_view::npos ? e : e + 3;
            }
            if (s.substr(i, 9) == "<![CDATA[") {
                size_t e = find_end(2, "]]>", i + 9);
                return e == std::string_view::npos ? e : e + 3;
            }
            if (i + 2 < s.size() && is_ascii_alpha(s[i + 2])) {
                size_t e = find_end(3, ">", i + 2);
                return e == std::string_view::npos ? e : e + 1;
            }
            return std::string_view::npos;
        }
        return scan_raw_html(s, i);
    }

    size_t Inlines::email_autolink(size_t i) const {
        static constexpr std::string_view local = ".!#$%&'*+/=?^_`{|}~-";
        size_t j = i;
        while (j < s.size() && (is_ascii_alnum(s[j]) || local.find(s[j]) != std::string_view::npos)) {
            ++j;
        }
        if (j == i || j >= s.size() || s[j] != '@') {
            return std::string_view::npos;
        }
        ++j;
        for (;;) {
            size_t b = j;
            while (j < s.size() && (is_ascii_alnum(s[j]) || s[j] == '-') && j - b < 63) {
                ++j;
            }
            if (j == b || s[b] == '-' || s[j - 1] == '-') {
                return std::string_view::npos;
            }
            if (j < s.size() && s[j] == '.') {
                ++j;
                continue;
            }
            return j < s.size() && s[j] == '>' ? j : std::string_view::npos;
        }
    }

    bool Inlines::extended_autolink(size_t end) {
        // a candidate is the "www." or the scheme before a '.' or a "://" of
        // the run, at the run's start or after white space, '*', '_', '~' or
        // '(' as the text spells it (an escaped '\*' too, an entity reference's
        // character not)
        for (size_t k = pos; k < end; ++k) {
            // the next '.' or ':', sixteen bytes a step
            k = size_t(sgcl::detail::text_simd::find_in_class(s.data() + k, s.data() + end, marks) - s.data());
            if (k >= end) {
                break;
            }
            const char c = s[k];
            size_t q = std::string_view::npos, d = std::string_view::npos;
            bool www = false;
            if (c == '.') {
                if (k >= pos + 3 && s.substr(k - 3, 4) == "www.") {   // "the text www.", as the section writes it
                    q = k - 3;
                    www = true;
                }
            } else if (k + 2 < s.size() && s[k + 1] == '/' && s[k + 2] == '/') {
                // http://, https:// and ftp:// (the section lists the first
                // two; GitHub's implementation links the third too)
                q = k >= pos + 5 && starts_with_ci(s, k - 5, "https") ? k - 5
                    : k >= pos + 4 && starts_with_ci(s, k - 4, "http") ? k - 4
                    : k >= pos + 3 && starts_with_ci(s, k - 3, "ftp")  ? k - 3
                                                                       : std::string_view::npos;
            }
            if (q == std::string_view::npos || (q > 0 && !autolink_boundary(s[q - 1]))) {
                continue;
            }
            // the domain; a "www." after a '_' inside the run of a domain
            // scanned before is answered from that run (a '_' is a boundary
            // and a domain character: "www.a_" over and over was a scan to
            // the end at each)
            const size_t at = www ? q : k + 3;
            if (domains.from == std::string_view::npos || at < domains.from || at >= domains.end) {
                domains = scan_domain_run(s, at);
            }
            d = domain_end(domains, at, www);
            // a URL's domain without a period, which the section asks of
            // every domain, is linked as GitHub's implementation links it,
            // but for one that starts with '-', which neither links
            if (!www && at < s.size() && s[at] == '-' &&!(domains.last_dot != std::string_view::npos && domains.last_dot > at)) {
                d = std::string_view::npos;
            }
            if (d == std::string_view::npos) {
                continue;
            }
            // then every character but white space and '<', its tail left out;
            // the domain ends in none of the characters trimmed
            size_t e = d;
            while (e < s.size() && !is_space_tab(s[e]) && s[e] != '\n' && s[e] != '<') {
                ++e;
            }
            e = trim_autolink(s, q, e);
            if (q > pos) {
                text(s.substr(pos, q - pos));
            }
            std::string_view x = s.substr(q, e - q);
            int link = add(Kind::link);
            t[link].marker = 'x';   // an extended autolink's (the fuzz harness reads it)
            t.ex(link).url = www ? "http://" + std::string(x) : std::string(x);
            int tx = t.make(Kind::text);
            t[tx].open = false;
            if (t.in_raw(x)) {
                t.raw_slice(tx, x);
            } else {
                t.chars_set(tx, x);
            }
            t.append_child(link, tx);
            pos = e;
            return true;
        }
        return false;
    }

    void Inlines::tidy(int leaf) {
        std::vector<int> todo{leaf};
        while (!todo.empty()) {
            int n = todo.back();
            todo.pop_back();
            for (int c = t[n].first; c >= 0;) {
                int next = t[c].next;
                if (t[c].k == Kind::text) {
                    t[c].marker = 0;
                    while (next >= 0 && t[next].k == Kind::text) {
                        Node& a = t[c];
                        const Node& b = t[next];
                        if (a.in_chars == b.in_chars && a.lit + a.lit_len == b.lit) {
                            a.lit_len += b.lit_len;   // side by side in one pool
                        } else if (b.lit_len > 0) {
                            uint32_t from = b.lit, size = b.lit_len;
                            bool b_chars = b.in_chars;
                            t.to_chars_end(c);
                            t.chars.append(b_chars ? t.chars : t.raw, from, size);
                            t[c].lit_len += size;
                        }
                        int nn = t[next].next;
                        t.unlink(next);
                        next = nn;
                    }
                    if (t[c].lit_len == 0) {
                        t.unlink(c);
                    }
                } else if (t[c].first >= 0) {
                    todo.push_back(c);
                }
                c = next;
            }
        }
    }

    DomainRun scan_domain_run(std::string_view s, size_t i) noexcept {
        auto domain_char = [](char c) noexcept {
            return is_ascii_alnum(c) || c == '-' || c == '_' || static_cast<unsigned char>(c) >= 0x80;
        };
        // the bytes of the domain character at j: 1, 2 for an escaped '_',
        // which counts as the '_' it stands for (cmark-gfm makes no link of
        // "www.x.org\_a" and "www.x\_y.org", as the old code did not: the
        // decoded domain has a '_' in its last two segments), or 0
        auto unit = [&](size_t j) noexcept -> size_t {
            if (j >= s.size()) {
                return 0;
            }
            if (domain_char(s[j])) {
                return 1;
            }
            return s[j] == '\\' && j + 1 < s.size() && s[j + 1] == '_' ? 2 : 0;
        };
        DomainRun r;
        r.from = i;
        size_t j = i, under = std::string_view::npos;   // the last '_' of the segment being read
        while (size_t u = unit(j)) {
            if (s[j + u - 1] == '_') {
                under = j + u - 1;
            }
            j += u;
            if (j + 1 < s.size() && s[j] == '.' && unit(j + 1)) {
                r.under_before = under;
                under = std::string_view::npos;
                r.last_dot = j;
                ++j;
            }
        }
        r.end = j;
        r.last_under = under;
        return r;
    }

    size_t trim_autolink(std::string_view s, size_t begin, size_t end) noexcept {
        end = std::min(end, s.size());
        long open = -1, close = 0;   // the parentheses in [begin, end), counted at the first ')'
        while (end > begin) {
            const char c = s[end - 1];
            if (c == '?' || c == '!' || c == '.' || c == ',' || c == ':' || c == '*' || c == '_' || c == '~' ||
                c == '\'' || c == '"') {
                --end;
            } else if (c == ')') {
                if (open < 0) {
                    open = 0;
                    for (size_t k = begin; k < end; ++k) {
                        open += s[k] == '(';
                        close += s[k] == ')';
                    }
                }
                if (close <= open) {
                    break;
                }
                --end;
                --close;
            } else if (c == ';') {
                // "&" and alphanumerics before it: an entity reference, left
                // out whole; else the ';' stays, and the link ends with it
                // (the section's rule; GitHub's implementation leaves out a
                // ';' alone too)
                size_t k = end - 1;
                while (k > begin && is_ascii_alnum(s[k - 1])) {
                    --k;
                }
                if (!(k > begin && s[k - 1] == '&' && k < end - 1)) {
                    break;
                }
                end = k - 1;
            } else {
                break;
            }
        }
        return end;
    }

    bool may_autolink(std::string_view s) noexcept {
        return s.find('@') != std::string_view::npos;
    }

    void autolink_text(Tree& t, int node) {
        // the pieces are slices of the node's text in the pool: a copy of the
        // view, which new nodes do not move
        uint32_t base = t[node].lit;
        bool pool = t[node].in_chars;
        std::string lit(t.literal(node));
        std::string_view s(lit);
        std::vector<int> pieces;   // new nodes, in order
        size_t done = 0;
        auto slice = [&](int n, size_t b, size_t e) {
            t[n].in_chars = pool;
            t[n].lit = base + uint32_t(b);
            t[n].lit_len = uint32_t(e - b);
        };
        auto flush_text = [&](size_t upto) {
            if (upto > done) {
                int n = t.make(Kind::text);
                t[n].open = false;
                slice(n, done, upto);
                pieces.push_back(n);
            }
        };
        auto link = [&](size_t b, size_t e, std::string url) {
            flush_text(b);
            int l = t.make(Kind::link);
            t[l].open = false;
            t.ex(l).url = std::move(url);
            int x = t.make(Kind::text);
            t[x].open = false;
            slice(x, b, e);
            t.append_child(l, x);
            pieces.push_back(l);
            done = e;
        };
        // at each '@': the local part before it, wherever it begins (an
        // address is "recognised within any text node", GFM 6.9, as
        // cmark-gfm reads it), the domain after it, and before the local part
        // "mailto:" or "xmpp:" (6.9's protocols, their names as the section
        // spells them) where no letter or digit stands before it (cmark-gfm),
        // which the link then holds
        auto local_char = [](char c) noexcept {
            return is_ascii_alnum(c) || c == '.' || c == '-' || c == '_' || c == '+';
        };
        auto protocol_at = [&](size_t i) noexcept {
            return i == 0 || !is_ascii_alnum(s[i - 1]);
        };
        size_t i = 0;
        while (i < s.size()) {
            if (s[i] != '@' || i <= done) {
                ++i;
                continue;
            }
            size_t b = i;
            while (b > done && local_char(s[b - 1])) {
                --b;
            }
            // the domain: segments of letters, digits, '-' and '_' after at
            // least one dot, its trailing '.' left out, its last character
            // neither '-' nor '_'
            size_t j = i + 1, end = std::string_view::npos;
            int dots = 0;
            while (j < s.size()) {
                size_t seg = j;
                while (j < s.size() && (is_ascii_alnum(s[j]) || s[j] == '-' || s[j] == '_')) {
                    ++j;
                }
                if (j == seg) {
                    break;
                }
                if (dots > 0) {
                    end = j;
                }
                if (j + 1 < s.size() && s[j] == '.' && (is_ascii_alnum(s[j + 1]) || s[j + 1] == '-' || s[j + 1] == '_')) {
                    ++dots;
                    ++j;
                    continue;
                }
                break;
            }
            // an address right before another '@' is none (cmark-gfm): the
            // next '@' takes its local part from the domain
            if (b == i || end == std::string_view::npos || s[end - 1] == '-' || s[end - 1] == '_' ||
                (end < s.size() && s[end] == '@')) {
                ++i;
                continue;
            }
            size_t from = std::string_view::npos;
            bool xmpp = false;
            if (b >= done + 7 && s.substr(b - 7, 7) == "mailto:" && protocol_at(b - 7)) {
                from = b - 7;
            } else if (b >= done + 5 && s.substr(b - 5, 5) == "xmpp:" && protocol_at(b - 5)) {
                from = b - 5;
                xmpp = true;
            }
            if (from != std::string_view::npos) {
                // xmpp's resource: '/' then letters, digits, '@' and '.', up
                // to the next '/', its trailing '.' left out (examples 634, 635)
                if (xmpp && end < s.size() && s[end] == '/') {
                    size_t r = end + 1;
                    while (r < s.size() && (is_ascii_alnum(s[r]) || s[r] == '@' || s[r] == '.')) {
                        ++r;
                    }
                    while (r > end + 1 && s[r - 1] == '.') {
                        --r;
                    }
                    if (r > end + 1) {
                        end = r;
                    }
                }
                link(from, end, std::string(s.substr(from, end - from)));
                i = end;
                continue;
            }
            link(b, end, "mailto:" + std::string(s.substr(b, end - b)));
            i = end;
        }
        if (pieces.empty()) {
            return;
        }
        flush_text(s.size());
        int at = node;
        for (int p : pieces) {
            t.insert_after(at, p);
            at = p;
        }
        t.unlink(node);
    }

    int parse_document(Tree& t, std::string_view text, const markdown_options& o) {
        const size_t given = text.size();   // what the limits are proportional to
        // a NUL is U+FFFD
        std::string input;
        if (text.find('\0') != std::string_view::npos) {
            input.reserve(text.size() + 16);
            for (char c : text) {
                if (c == '\0') {
                    input.append("\xEF\xBF\xBD");
                } else {
                    input.push_back(c);
                }
            }
            text = input;
        }
        References refs;
        Blocks blocks(t, refs, o);
        blocks.run(text, given);
        int doc = blocks.doc;
        // what references may copy into links: the size of the document, at
        // least 100 000 bytes (cmark's limit)
        Inlines inlines(t, refs, o, std::max(given, size_t(100000)));
        std::vector<int> todo;
        for (int n : blocks.leaves) {
            if (t[n].hidden) {
                t.unlink(n);
                continue;
            }
            Kind k = t[n].k;
            if (k != Kind::paragraph && k != Kind::heading && k != Kind::table_cell) {
                continue;   // a paragraph made a table
            }
            std::string_view content = t.literal(n);
            // a task list item: [ ], [x] or [X] at the start of its first
            // paragraph, then white space (5.3): a space or a tab, or a line
            // end with more of the paragraph after it; "- [ ]" alone is text,
            // as cmark-gfm writes it
            if (o.task_lists && k == Kind::paragraph && t[n].parent >= 0 && t[t[n].parent].k == Kind::item &&
                t[t[n].parent].first == n && content.size() > 3 && content[0] == '[' && content[2] == ']' &&
                (content[1] == ' ' || content[1] == 'x' || content[1] == 'X') &&
                (is_space_tab(content[3]) || (content[3] == '\n' && content.find_first_not_of(" \t\n", 4) !=
                                                                         std::string_view::npos))) {
                t[t[n].parent].checked = content[1] == ' ' ? 0 : 1;
                size_t skip = 3;
                while (skip < content.size() && (is_space_tab(content[skip]) || content[skip] == '\n')) {
                    ++skip;
                }
                content.remove_prefix(skip);
                if (content.empty()) {
                    // the marker alone: no paragraph after it, as cmark-gfm
                    // writes it (an empty <p></p> in a loose list before)
                    t.unlink(n);
                    continue;
                }
            }
            while (!content.empty() && (content.back() == '\n' || is_space_tab(content.back()))) {
                content.remove_suffix(1);
            }
            inlines.parse(n, content);
            if (o.autolinks) {
                // the texts of this leaf outside links
                todo.assign(1, n);
                while (!todo.empty()) {
                    int x = todo.back();
                    todo.pop_back();
                    for (int c = t[x].last; c >= 0;) {
                        int prev = t[c].prev;
                        Kind ck = t[c].k;
                        if (ck == Kind::text) {
                            if (may_autolink(t.literal(c))) {
                                autolink_text(t, c);
                            }
                        } else if (ck != Kind::link && ck != Kind::image && t[c].first >= 0) {
                            todo.push_back(c);
                        }
                        c = prev;
                    }
                }
            }
        }
        return doc;
    }
}
