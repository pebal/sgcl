//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/html.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/collected_array.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/html.h>
#include <src/txt/detail/html_tokenizer.h>
#include <src/txt/detail/html_tree.h>
#include <src/txt/detail/text_out.h>
#include <src/txt/html_state.h>
#include <src/txt/detail/string_out.h>
#include <src/core/detail/text_simd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        bool html_open(TextOut& out, const HtmlNodeData& n, bool scripting) {
            switch (n.kind) {
                case html::KElement:
                    out.push_back('<');
                    out.append(n.name.as_string_view());
                    for (const html_attribute& a : n.attrs) {
                        out.push_back(' ');
                        out.append(a.name.as_string_view());
                        out.append("=\"");
                        html_escape(out, a.value.as_string_view(), true);
                        out.push_back('"');
                    }
                    out.push_back('>');
                    return !(n.ns == html::NsHtml && html_void(n.name.as_string_view()));
                case html::KText: {
                    const HtmlNodeData* p = n.parent.get();
                    bool raw = p && p->kind == html::KElement && p->ns == html::NsHtml
                        && (html::one_of(p->name.as_string_view(), {"style", "script", "xmp", "iframe", "noembed", "noframes",
                                                          "plaintext"})
                            || (scripting && p->name.as_string_view() == "noscript"));
                    if (raw) {
                        out.append(n.data.as_string_view());
                    } else {
                        html_escape(out, n.data.as_string_view(), false);
                    }
                    return false;
                }
                case html::KComment:
                    out.append("<!--");
                    out.append(n.data.as_string_view());
                    out.append("-->");
                    return false;
                case html::KDoctype:
                    out.append("<!DOCTYPE ");
                    out.append(n.data.as_string_view());
                    out.push_back('>');
                    return false;
                default:
                    return true;
            }
        }

        void html_serialize_walk(TextOut& out, const HtmlNodeData& start, bool self, bool scripting) {
            struct Frame {
                const HtmlNodeData* node;
                size_t next;             // the next child; the template's contents first
                bool in_content;
                bool close;
            };
            std::vector<Frame> stack;
            auto push = [&](const HtmlNodeData& n, bool close) {
                stack.push_back(Frame{&n, 0, bool(n.content), close});
            };
            if (self) {
                if (!html_open(out, start, scripting)) {
                    return;
                }
                push(start, start.kind == html::KElement);
            } else {
                push(start, false);
            }
            while (!stack.empty()) {
                Frame& f = stack.back();
                const HtmlNodeData& owner = f.in_content ? *HtmlBuilder::data(f.node->content) : *f.node;
                if (f.next < owner.children.size()) {
                    const HtmlNodeData& c = *HtmlBuilder::data(owner.children[f.next++]);
                    if (html_open(out, c, scripting)) {
                        push(c, c.kind == html::KElement);
                    }
                    continue;
                }
                if (f.in_content) {
                    f.in_content = false;
                    f.next = 0;
                    continue;
                }
                if (f.close) {
                    out.append("</");
                    out.append(f.node->name.as_string_view());
                    out.push_back('>');
                }
                stack.pop_back();
            }
        }
    }

    optional<string> html_node::attribute(string_view name) const noexcept {
        if (_n) {
            for (const html_attribute& a : _n->attrs) {
                if (a.name == name) {
                    return a.value;
                }
            }
        }
        return nullopt;
    }

    html_node html_node::next_sibling() const noexcept {
        if (!_n || !_n->parent) {
            return html_node();
        }
        const auto& siblings = _n->parent->children;
        return _n->index + 1 < siblings.size() && siblings[_n->index]._n.get() == _n.get() ? siblings[_n->index + 1]
                                                                                           : html_node();
    }

    html_node html_node::previous_sibling() const noexcept {
        if (!_n || !_n->parent || _n->index == 0) {
            return html_node();
        }
        const auto& siblings = _n->parent->children;
        return siblings[_n->index]._n.get() == _n.get() ? siblings[_n->index - 1] : html_node();
    }

    string html_node::inner_html() const {
        if (!_n) {
            return string();
        }
        detail::TextOut out;
        detail::html_serialize_children(out, *_n, true);
        return out.finish();
    }

    string html_node::outer_html() const {
        if (!_n) {
            return string();
        }
        detail::TextOut out;
        detail::html_serialize(out, *_n, true);
        return out.finish();
    }

    vector<html_node> html_node::elements(string_view name) const {
        vector<html_node> out;
        if (!_n) {
            return out;
        }
        // an explicit stack: a document may nest deeper than a thread's stack allows
        std::vector<const detail::HtmlNodeData*> stack;
        for (size_t k = _n->children.size(); k-- > 0;) {
            stack.push_back(_n->children[k]._n.get());
        }
        while (!stack.empty()) {
            const detail::HtmlNodeData* d = stack.back();
            stack.pop_back();
            if (d->kind == detail::html::KElement && (name.empty() || d->name == name)) {
                // the handle: the parent's child word (kept alive by the parent)
                const detail::HtmlNodeData* p = d->parent.get();
                out.push_back(p ? p->children[d->index] : html_node());
            }
            for (size_t k = d->children.size(); k-- > 0;) {
                stack.push_back(d->children[k]._n.get());
            }
        }
        return out;
    }

    html_node html_node::element_by_id(string_view id) const noexcept {
        if (!_n) {
            return html_node();
        }
        std::vector<const detail::HtmlNodeData*> stack;
        for (size_t k = _n->children.size(); k-- > 0;) {
            stack.push_back(_n->children[k]._n.get());
        }
        while (!stack.empty()) {
            const detail::HtmlNodeData* d = stack.back();
            stack.pop_back();
            if (d->kind == detail::html::KElement) {
                for (const html_attribute& a : d->attrs) {
                    if (a.name.as_string_view() == "id" && a.value == id) {
                        return d->parent->children[d->index];
                    }
                }
            }
            for (size_t k = d->children.size(); k-- > 0;) {
                stack.push_back(d->children[k]._n.get());
            }
        }
        return html_node();
    }

    html_node html_document::html() const noexcept {
        html_node r = root();
        if (_d && _d->fragment) {
            return r;
        }
        for (size_t k = 0; k < r.size(); ++k) {
            if (r[k].kind() == html_node_kind::element && r[k].name().as_string_view() == "html") {
                return r[k];
            }
        }
        return html_node();
    }

    html_node html_document::head() const noexcept {
        html_node h = html();
        for (size_t k = 0; k < h.size(); ++k) {
            if (h[k].kind() == html_node_kind::element && h[k].name().as_string_view() == "head" && h[k].ns() == html_namespace::html) {
                return h[k];
            }
        }
        return html_node();
    }

    html_node html_document::body() const noexcept {
        html_node h = html();
        for (size_t k = 0; k < h.size(); ++k) {
            if (h[k].kind() == html_node_kind::element && h[k].ns() == html_namespace::html
                && (h[k].name().as_string_view() == "body" || h[k].name().as_string_view() == "frameset")) {
                return h[k];
            }
        }
        return html_node();
    }

    string html_document::title() const {
        auto titles = root().elements("title");
        for (const html_node& t : titles) {
            if (t.ns() != html_namespace::html) {
                continue;
            }
            // the title straight into its string (DESIGN 1028): the text read
            // where it lies, no std::string of it or of the result
            const string text = t.text();
            detail::StringOut out;
            out.reserve(text.size());
            bool space = false;
            for (char c : text.as_string_view()) {
                if (detail::html::html_ws(c)) {
                    space = !out.empty();
                    continue;
                }
                if (space) {
                    out.push_back(' ');
                    space = false;
                }
                out.push_back(c);
            }
            return out.finish();
        }
        return string();
    }

    namespace detail {
        HtmlSanitizer::HtmlSanitizer(const html_sanitizer_options& opts) : o(opts) {
            if (o.elements.empty()) {
                for (const char* e : {"a", "abbr", "acronym", "address", "article", "aside", "b", "bdi", "bdo",
                                      "blockquote", "br", "caption", "cite", "code", "col", "colgroup", "dd", "del",
                                      "details", "dfn", "div", "dl", "dt", "em", "figcaption", "figure", "footer",
                                      "h1", "h2", "h3", "h4", "h5", "h6", "header", "hr", "i", "img", "ins", "kbd",
                                      "li", "mark", "ol", "p", "pre", "q", "rp", "rt", "ruby", "s", "samp",
                                      "section", "small", "span", "strike", "strong", "sub", "summary", "sup",
                                      "table", "tbody", "td", "tfoot", "th", "thead", "time", "tr", "tt", "u", "ul",
                                      "var", "wbr"}) {
                    elements.emplace_back(e);
                }
            } else {
                for (const string& e : o.elements) {
                    elements.emplace_back(e.as_string_view());
                }
            }
            if (o.attributes.empty()) {
                for (const char* a : {"*:title", "*:lang", "*:dir", "a:href", "img:src", "img:alt", "img:width",
                                      "img:height", "td:colspan", "td:rowspan", "th:colspan", "th:rowspan",
                                      "th:scope", "ol:start", "ol:type", "ol:reversed", "li:value", "q:cite",
                                      "blockquote:cite", "del:cite", "ins:cite", "del:datetime", "ins:datetime",
                                      "time:datetime", "abbr:title", "col:span", "colgroup:span", "details:open"}) {
                    attributes.emplace_back(a);
                }
            } else {
                for (const string& a : o.attributes) {
                    attributes.emplace_back(a.as_string_view());
                }
            }
            if (o.url_schemes.empty()) {
                schemes = {"http", "https", "mailto"};
            } else {
                for (const string& s : o.url_schemes) {
                    std::string l;
                    for (char c : s.as_string_view()) {
                        l.push_back(html::ascii_lower(c));
                    }
                    schemes.push_back(l);
                }
            }
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        auto HtmlBuilder::one(int i, const tracked_ptr<const HtmlNodeData>& parent, uint32_t index) -> tracked_ptr<HtmlNodeData> {
            const html::Node& src = t.nodes[size_t(i)];
            auto d = make_tracked<HtmlNodeData>();
            d->kind = src.kind;
            d->ns = src.ns;
            d->index = index;
            d->order = made++;
            d->name = name(src.name);
            d->data = str(src.data);
            d->parent = parent;
            if (!src.attrs.empty()) {
                d->attrs = sgcl::detail::CollectedArray<html_attribute>::made(src.attrs.size(), [&](size_t k) {
                    return html_attribute{str(src.attrs[k].name), str(src.attrs[k].value)};
                });
            }
            size_t count = 0;
            for (int c = src.first; c >= 0; c = t.nodes[size_t(c)].next) {
                ++count;
            }
            if (count) {
                d->children = dynamic_array<html_node>(count);
            }
            return d;
        }

        string HtmlBuilder::name(const html::Name& n) {
            if (n.empty()) {
                return string();
            }
            string& s = names[n.id()];
            if (s.empty()) {
                s = string(std::string_view(n.str()));
            }
            return s;
        }

        string HtmlBuilder::code(const char* c) {
            // a handful of distinct codes a document: a walk of those seen
            for (const auto& [seen, at] : code_index) {
                if (seen == c) {
                    return codes[at];
                }
            }
            code_index.emplace_back(c, codes.size());
            codes.push_back(string(c));
            return codes.back();
        }

        auto HtmlBuilder::node(int root) -> tracked_ptr<HtmlNodeData> {
            tracked_ptr<HtmlNodeData> top = one(root, tracked_ptr<const HtmlNodeData>(), 0);
            // what is still to be filled, in managed memory where the collector sees it
            vector<pair<int, tracked_ptr<HtmlNodeData>>> todo;
            todo.push_back(pair<int, tracked_ptr<HtmlNodeData>>(root, top));
            while (!todo.empty()) {
                int i = todo.back().first;
                tracked_ptr<HtmlNodeData> d = todo.back().second;
                todo.pop_back();
                const html::Node& src = t.nodes[size_t(i)];
                tracked_ptr<const HtmlNodeData> self(d);
                uint32_t k = 0;
                for (int c = src.first; c >= 0; c = t.nodes[size_t(c)].next, ++k) {
                    tracked_ptr<HtmlNodeData> child = one(c, self, k);
                    d->children[k] = html_node(tracked_ptr<const HtmlNodeData>(child));
                    todo.push_back(pair<int, tracked_ptr<HtmlNodeData>>(c, child));
                }
                if (src.content >= 0) {
                    tracked_ptr<HtmlNodeData> content = one(src.content, self, 0);
                    d->content = html_node(tracked_ptr<const HtmlNodeData>(content));
                    todo.push_back(pair<int, tracked_ptr<HtmlNodeData>>(src.content, content));
                }
            }
            return top;
        }

        auto HtmlBuilder::document(const html::Tree& t, bool fragment, bool scripting) -> html_document {
            HtmlBuilder b{t, {}, {}, {}, 0};
            b.names.resize(t.names.size());
            auto d = make_tracked<HtmlDocData>();
            int root = fragment ? t.fragment_root : t.document;
            d->root = html_node(tracked_ptr<const HtmlNodeData>(b.node(root)));
            if (!t.errors.empty()) {
                d->errors = sgcl::detail::CollectedArray<html_parse_error>::made(t.errors.size(), [&](size_t k) {
                    return html_parse_error{t.errors[k].offset, b.code(t.errors[k].code)};
                });
            }
            d->quirks = t.quirks;
            d->limited_quirks = t.limited_quirks;
            d->fragment = fragment;
            d->scripting = scripting;
            html_document doc;
            doc._d = tracked_ptr<const HtmlDocData>(std::move(d));
            return doc;
        }

        auto HtmlBuilder::parse(std::string_view text, const html_options& o) -> html_document {
            std::string buffer;
            std::string_view input = html::preprocess(text, buffer);
            html::TreeBuilder tb(input, o.scripting, o.collect_errors);
            html::Tree tree = tb.parse();
            return document(tree, false, o.scripting);
        }
    }

    html_node html_document::root() const noexcept {
        return _d ? _d->root : html_node();
    }

    slice<const html_parse_error> html_document::errors() const noexcept {
        return _d ? _d->errors.as_slice() : slice<const html_parse_error>();
    }

    bool html_document::quirks() const noexcept {
        return _d && _d->quirks;
    }

    bool html_document::limited_quirks() const noexcept {
        return _d && _d->limited_quirks;
    }

    string html_document::to_string() const {
        if (!_d) {
            return string();
        }
        detail::TextOut out;
        detail::html_serialize_children(out, *detail::HtmlBuilder::data(_d->root), _d->scripting);
        return out.finish();
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        auto HtmlBuilder::parse_fragment(std::string_view text, std::string_view context,
                                            const html_options& o) -> html_document {
            std::string buffer;
            std::string_view input = html::preprocess(text, buffer);
            html::TreeBuilder tb(input, o.scripting, o.collect_errors);
            std::string ctx;
            for (char c : context) {
                ctx.push_back(html::ascii_lower(c));
            }
            html::Tree tree = tb.parse_fragment(ctx.empty() ? std::string_view("body") : std::string_view(ctx));
            return document(tree, true, o.scripting);
        }

        // A run with nothing to escape goes out in one append, found sixteen
        // bytes a step; the specials one by one
        void html_escape(TextOut& out, std::string_view s, bool attribute) {
            namespace ts = sgcl::detail::text_simd;
            const auto text_stops = ts::small_set('&', '<', '>', '\xC2');
            const auto attribute_stops = ts::small_set('&', '<', '>', '\xC2', '"');
            const char* p = s.data();
            const char* const end = p + s.size();
            while (p != end) {
                const char* q = attribute ? ts::find_first_of(p, end, attribute_stops) : ts::find_first_of(p, end, text_stops);
                if (q != p) {
                    out.append(std::string_view(p, size_t(q - p)));
                }
                if (q == end) {
                    break;
                }
                switch (*q) {
                    case '&': out.append("&amp;"); break;
                    case '<': out.append("&lt;"); break;
                    case '>': out.append("&gt;"); break;
                    case '"': out.append("&quot;"); break;
                    default:   // 0xC2: U+00A0 when 0xA0 follows
                        if (end - q >= 2 && q[1] == '\xA0') {
                            out.append("&nbsp;");
                            ++q;
                        } else {
                            out.push_back(*q);
                        }
                        break;
                }
                p = q + 1;
            }
        }

        bool HtmlSanitizer::allowed_element(std::string_view n) const {
            for (const std::string& e : elements) {
                if (e == n) {
                    return true;
                }
            }
            return false;
        }

        bool HtmlSanitizer::allowed_attribute(std::string_view element, std::string_view name) const {
            for (const std::string& a : attributes) {
                size_t colon = a.find(':');
                if (colon == std::string::npos) {
                    if (a == name) {
                        return true;
                    }
                    continue;
                }
                std::string_view e(a.data(), colon), n(a.data() + colon + 1, a.size() - colon - 1);
                if ((e == "*" || e == element) && n == name) {
                    return true;
                }
            }
            return false;
        }

        bool HtmlSanitizer::allowed_url(std::string_view v) const {
            // the leading and trailing white space and controls a browser strips
            size_t b = 0, e = v.size();
            while (b < e && (unsigned char)v[b] <= 0x20) {
                ++b;
            }
            while (e > b && (unsigned char)v[e - 1] <= 0x20) {
                --e;
            }
            std::string u;
            for (size_t k = b; k < e; ++k) {
                char c = v[k];
                if (c != '\t' && c != '\n' && c != '\r') {   // the URL parser drops these
                    u.push_back(c);
                }
            }
            size_t colon = u.find(':');
            size_t stop = u.find_first_of("/?#");
            if (colon == std::string::npos || (stop != std::string::npos && stop < colon)) {
                return o.relative_urls;
            }
            std::string scheme;
            for (size_t k = 0; k < colon; ++k) {
                char c = u[k];
                if (!(html::ascii_alnum(c) || c == '+' || c == '-' || c == '.')) {
                    return false;
                }
                scheme.push_back(html::ascii_lower(c));
            }
            if (scheme.empty()) {
                return false;
            }
            for (const std::string& s : schemes) {
                if (s == scheme) {
                    return true;
                }
            }
            return false;
        }

        bool HtmlSanitizer::dropped_with_content(std::string_view n) noexcept {
            return html::one_of(n, {"script", "style", "iframe", "object", "embed", "template", "noscript",
                                    "textarea", "select", "title", "frameset", "frame", "noframes", "noembed", "xmp",
                                    "plaintext", "math", "svg", "head", "applet", "audio", "video", "canvas",
                                    "form", "button", "input", "option", "optgroup"});
        }

        bool HtmlSanitizer::open(const HtmlNodeData& n, bool& close) {
            close = false;
            switch (n.kind) {
                case html::KText:
                    html_escape(out, n.data.as_string_view(), false);
                    return false;
                case html::KComment:
                    if (o.keep_comments) {
                        out.append("<!--");
                        // a comment that could close early or open another is made safe
                        for (char c : n.data.as_string_view()) {
                            out.push_back(c == '-' || c == '<' || c == '>' ? ' ' : c);
                        }
                        out.append("-->");
                    }
                    return false;
                case html::KElement:
                    break;
                default:
                    return true;
            }
            std::string_view name = n.name.as_string_view();
            if (n.ns != html::NsHtml || dropped_with_content(name)) {
                return false;
            }
            if (!allowed_element(name)) {
                return true;   // unwrapped: its children kept
            }
            out.push_back('<');
            out.append(name);
            bool link = name == "a";
            bool has_href = false;
            for (const html_attribute& a : n.attrs) {
                std::string_view an = a.name.as_string_view();
                if (!allowed_attribute(name, an)) {
                    continue;
                }
                if (an.size() >= 2 && html::ascii_lower(an[0]) == 'o' && html::ascii_lower(an[1]) == 'n') {
                    continue;   // never an event handler, whatever the list says
                }
                if (an == "style") {
                    continue;
                }
                if (url_attribute(an) && !allowed_url(a.value.as_string_view())) {
                    continue;
                }
                if (link && o.nofollow && an == "rel") {
                    continue;
                }
                has_href = has_href || an == "href";
                out.push_back(' ');
                out.append(an);
                out.append("=\"");
                html_escape(out, a.value.as_string_view(), true);
                out.push_back('"');
            }
            if (link && o.nofollow && has_href) {
                out.append(" rel=\"nofollow noopener noreferrer\"");
            }
            out.push_back('>');
            if (html_void(name)) {
                return false;
            }
            close = true;
            return true;
        }

        void HtmlSanitizer::children(const HtmlNodeData& root) {
            struct Frame {
                const HtmlNodeData* node;
                size_t next;
                bool close;
            };
            std::vector<Frame> stack{Frame{&root, 0, false}};
            while (!stack.empty()) {
                Frame& f = stack.back();
                if (f.next < f.node->children.size()) {
                    const HtmlNodeData& c = *HtmlBuilder::data(f.node->children[f.next++]);
                    bool close;
                    if (open(c, close)) {
                        stack.push_back(Frame{&c, 0, close});
                    }
                    continue;
                }
                if (f.close) {
                    out.append("</");
                    out.append(f.node->name.as_string_view());
                    out.push_back('>');
                }
                stack.pop_back();
            }
        }

        auto HtmlSanitizer::run(std::string_view html, const html_sanitizer_options& o) -> string {
            html_options parse_options;
            parse_options.scripting = false;   // a <noscript>'s content is markup, dropped with it
            html_document doc = HtmlBuilder::parse_fragment(html, "body", parse_options);
            HtmlSanitizer s(o);
            s.children(*HtmlBuilder::data(doc.root()));
            return s.out.finish();
        }
    }
}

namespace sgcl::inline v1::txt {
    string html_node::text() const {
        if (!_n) {
            return string();
        }
        detail::TextOut out;
        detail::html_text(out, *_n);
        return out.finish();
    }

    html_document html_document::parse(string_view text, const html_options& o) {
        return detail::HtmlBuilder::parse(text, o);
    }

    html_document html_document::parse_fragment(string_view text, string_view context, const html_options& o) {
        return detail::HtmlBuilder::parse_fragment(text, context, o);
    }

    string sanitize_html(string_view html, const html_sanitizer_options& o) {
        return detail::HtmlSanitizer::run(html, o);
    }
}
