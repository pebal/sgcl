//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::html_document against gumbo-parser: the documents of
// tests/txt/html_vectors.h (tools/html_vectors.py) parsed into the trees gumbo
// builds (its split text nodes joined, as the standard joins them), read
// through the public nodes; then the serialization, the fragments, the
// errors, the sanitizer and the boundaries. What html_document and
// sanitize_html write read by references, live (inventory 1273, txt.3): Go's
// golang.org/x/net/html (tests/txt/go_html, built offline from the module
// cache) parses the serialization into the tree it was written from, and
// python3's html.parser (tests/txt/html_tokens.py) reads its tokens.
#include <tests/types.h>
#include <tests/txt/html_vectors.h>
#include <tests/common/small_stack.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
    string s(const char* t) {
        return string(t);
    }

    void line(std::string& out, int depth) {
        out += "| ";
        for (int i = 0; i < depth; ++i) {
            out += "  ";
        }
    }

    std::string attr_display(const txt::html_node& e, const std::string& name) {
        if (e.ns() != txt::html_namespace::html) {
            for (const char* p : {"xlink:actuate", "xlink:arcrole", "xlink:href", "xlink:role", "xlink:show",
                                  "xlink:title", "xlink:type", "xml:lang", "xml:space", "xmlns:xlink"}) {
                if (name == p) {
                    std::string r = name;
                    r[r.find(':')] = ' ';
                    return r;
                }
            }
            if (name == "xmlns") {
                return "xmlns xmlns";
            }
        }
        return name;
    }

    // html5lib's format, through the public nodes
    void dump(std::string& out, const txt::html_node& n, int depth) {
        switch (n.kind()) {
            case txt::html_node_kind::element: {
                line(out, depth);
                out += n.ns() == txt::html_namespace::svg ? "<svg " : n.ns() == txt::html_namespace::mathml ? "<math " : "<";
                out += std::string(n.name().as_string_view()) + ">\n";
                std::vector<std::pair<std::string, std::string>> attrs;
                for (const auto& a : n.attributes()) {
                    attrs.emplace_back(attr_display(n, std::string(a.name.as_string_view())), std::string(a.value.as_string_view()));
                }
                std::sort(attrs.begin(), attrs.end());
                for (auto& a : attrs) {
                    line(out, depth + 1);
                    out += a.first + "=\"" + a.second + "\"\n";
                }
                if (n.content()) {
                    line(out, depth + 1);
                    out += "content\n";
                    for (size_t k = 0; k < n.content().size(); ++k) {
                        dump(out, n.content()[k], depth + 2);
                    }
                }
                for (size_t k = 0; k < n.size(); ++k) {
                    dump(out, n[k], depth + 1);
                }
                break;
            }
            case txt::html_node_kind::text:
                line(out, depth);
                out += "\"" + std::string(n.data().as_string_view()) + "\"\n";
                break;
            case txt::html_node_kind::comment:
                line(out, depth);
                out += "<!-- " + std::string(n.data().as_string_view()) + " -->\n";
                break;
            case txt::html_node_kind::doctype:
                line(out, depth);
                out += "<!DOCTYPE " + std::string(n.data().as_string_view()) + ">\n";
                break;
            default:
                break;
        }
    }

    std::string tree(const txt::html_document& d) {
        std::string out;
        for (size_t k = 0; k < d.root().size(); ++k) {
            dump(out, d.root()[k], 0);
        }
        return out;
    }
}

TEST(Html_Tests, GumboVectors) {
    txt::html_options o;
    o.scripting = false;   // as gumbo parses
    size_t bad = 0;
    for (const auto& v : HtmlVectors) {
        auto d = txt::html_document::parse(string(std::string_view(v.document, v.size)), o);
        std::string got = tree(d);
        std::string want = v.tree;
        // the vectors print a DOCTYPE's identifiers, which the dump above leaves out
        if (want.rfind("| <!DOCTYPE ", 0) == 0) {
            size_t e = want.find('\n');
            std::string first = want.substr(0, e);
            size_t q = first.find(" \"");
            if (q != std::string::npos) {
                want = first.substr(0, q) + ">" + want.substr(e);
            }
        }
        if (got != want && ++bad <= 10) {
            ADD_FAILURE() << std::string(v.document, v.size) << "\n--- got\n" << got << "--- want\n" << want;
        }
    }
    EXPECT_EQ(bad, 0u) << "of " << std::size(HtmlVectors);
}

TEST(Html_Tests, Document) {
    auto d = txt::html_document::parse(s("<!DOCTYPE html><title> A \n b </title><p id=x class='c d'>Hi <a href='/u?a=1&amp;b'>link</a>"
                                         "<template><b>t</b></template><svg viewbox='0 0 1 1'><circle/></svg>"));
    EXPECT_FALSE(d.quirks());
    EXPECT_EQ(d.title(), s("A b"));
    EXPECT_EQ(d.html().name(), s("html"));
    EXPECT_EQ(d.head().name(), s("head"));
    EXPECT_EQ(d.body().name(), s("body"));
    auto p = d.root().element_by_id(s("x"));
    ASSERT_TRUE(bool(p));
    EXPECT_EQ(p.name(), s("p"));
    EXPECT_EQ(*p.attribute(s("class")), s("c d"));
    EXPECT_FALSE(p.attribute(s("style")).has_value());
    EXPECT_EQ(p.parent(), d.body());
    EXPECT_EQ(p.size(), 4u);
    EXPECT_EQ(p.first_child().data(), s("Hi "));
    EXPECT_EQ(p.first_child().next_sibling().name(), s("a"));
    EXPECT_EQ(p[1].previous_sibling(), p[0]);
    EXPECT_FALSE(bool(p[3].next_sibling()));
    EXPECT_FALSE(bool(p[9]));
    auto tmpl = p[2];
    EXPECT_EQ(tmpl.size(), 0u);
    EXPECT_EQ(tmpl.content().kind(), txt::html_node_kind::fragment);
    EXPECT_EQ(tmpl.inner_html(), s("<b>t</b>"));
    auto svg = p[3];
    EXPECT_EQ(svg.ns(), txt::html_namespace::svg);
    EXPECT_EQ(*svg.attribute(s("viewBox")), s("0 0 1 1"));
    EXPECT_EQ(svg[0].name(), s("circle"));
    EXPECT_EQ(d.body().text(), s("Hi link"));   // a template's contents are not text of the document
    EXPECT_EQ(d.root().elements(s("a")).size(), 1u);
    EXPECT_EQ(d.root().elements().size(), 9u);   // html head title body p a template svg circle, in order
    EXPECT_EQ(d.root().elements()[0].name(), s("html"));
    EXPECT_EQ(d.to_string(), s("<!DOCTYPE html><html><head><title> A \n b </title></head><body><p id=\"x\" class=\"c d\">Hi "
                               "<a href=\"/u?a=1&amp;b\">link</a><template><b>t</b></template><svg viewBox=\"0 0 1 1\">"
                               "<circle></circle></svg></p></body></html>"));
    // the serialization reads back to the same tree
    auto again = txt::html_document::parse(d.to_string());
    EXPECT_EQ(again.to_string(), d.to_string());
}

TEST(Html_Tests, Serialization) {
    auto d = txt::html_document::parse(s("<p title='a\"b&c<d>e&nbsp;'>x &amp; y &lt; z&nbsp;<br>"
                                         "<script>if (a < b && c) {}</script><style>p > q {}</style><textarea>&lt;</textarea>"));
    EXPECT_EQ(d.body().inner_html(),
              s("<p title=\"a&quot;b&amp;c&lt;d&gt;e&nbsp;\">x &amp; y &lt; z&nbsp;<br><script>if (a < b && c) {}</script>"
                "<style>p > q {}</style><textarea>&lt;</textarea></p>"));
    // noscript is raw text when scripting is on, markup when off (in a body: before it, in the head)
    EXPECT_EQ(txt::html_document::parse(s("<body><noscript><b>x</b></noscript>")).body().inner_html(),
              s("<noscript><b>x</b></noscript>"));
    txt::html_options off;
    off.scripting = false;
    EXPECT_EQ(txt::html_document::parse(s("<body><noscript><b>x</b></noscript>"), off).body().inner_html(),
              s("<noscript><b>x</b></noscript>"));
    EXPECT_EQ(txt::html_document::parse(s("<body><noscript><b>x</b></noscript>")).body()[0][0].kind(),
              txt::html_node_kind::text);
    EXPECT_EQ(txt::html_document::parse(s("<body><noscript><b>x</b></noscript>"), off).body()[0][0].name(), s("b"));
    EXPECT_EQ(txt::html_document::parse(s("<noscript><b>x</b></noscript>")).head()[0].name(), s("noscript"));
    // comments and the DOCTYPE
    EXPECT_EQ(txt::html_document::parse(s("<!--a--><!DOCTYPE html><!--b-->")).to_string(),
              s("<!--a--><!DOCTYPE html><!--b--><html><head></head><body></body></html>"));
}

TEST(Html_Tests, Fragments) {
    auto f = txt::html_document::parse_fragment(s("<td>a</td><p>b"));
    EXPECT_EQ(f.to_string(), s("a<p>b</p>"));   // a td outside a table is dropped, its text kept
    auto t = txt::html_document::parse_fragment(s("<td>a</td>"), s("tr"));
    EXPECT_EQ(t.to_string(), s("<td>a</td>"));
    EXPECT_EQ(txt::html_document::parse_fragment(s("<b>x</b>"), s("textarea")).to_string(), s("&lt;b&gt;x&lt;/b&gt;"));
    EXPECT_EQ(txt::html_document::parse_fragment(s("<b>x</b>"), s("script")).root()[0].data(), s("<b>x</b>"));
    EXPECT_EQ(txt::html_document::parse_fragment(s("<tr><td>1"), s("TABLE")).to_string(),
              s("<tbody><tr><td>1</td></tr></tbody>"));
    EXPECT_EQ(txt::html_document::parse_fragment(s("<option>a<option>b"), s("select")).to_string(),
              s("<option>a</option><option>b</option>"));
    EXPECT_EQ(f.root().name(), s("html"));
    EXPECT_EQ(f.html(), f.root());
}

TEST(Html_Tests, ErrorsAndQuirks) {
    txt::html_options o;
    o.collect_errors = true;
    static const char text[] = "<p>a\0b</p></div><a b=1 b=2>";
    auto d = txt::html_document::parse(string(std::string_view(text, sizeof text - 1)), o);
    std::vector<std::string> codes;
    for (const auto& e : d.errors()) {
        codes.emplace_back(e.code.as_string_view());
    }
    auto has = [&](const char* c) { return std::find(codes.begin(), codes.end(), c) != codes.end(); };
    EXPECT_TRUE(has("missing-doctype"));
    EXPECT_TRUE(has("unexpected-null-character"));
    EXPECT_TRUE(has("duplicate-attribute"));
    EXPECT_TRUE(has("unexpected-end-tag"));
    EXPECT_TRUE(d.quirks());
    EXPECT_TRUE(txt::html_document::parse(s("<p>")).errors().empty());   // not collected unless asked
    EXPECT_FALSE(txt::html_document::parse(s("<!DOCTYPE html>")).quirks());
    EXPECT_TRUE(txt::html_document::parse(s("<!DOCTYPE html PUBLIC \"-//W3C//DTD HTML 3.2 Final//EN\">")).quirks());
    EXPECT_TRUE(txt::html_document::parse(s("<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Transitional//EN\" \"x\">"))
                    .limited_quirks());
    // quirks: a table does not close an open p
    EXPECT_EQ(txt::html_document::parse(s("<p><table>")).body().inner_html(), s("<p><table></table></p>"));
    EXPECT_EQ(txt::html_document::parse(s("<!DOCTYPE html><p><table>")).body().inner_html(), s("<p></p><table></table>"));
}

TEST(Html_Tests, Input) {
    // CR and CRLF, a byte-order mark kept as text, bytes that are not UTF-8
    auto d = txt::html_document::parse(s("<p>a\r\nb\rc</p><p>\xff\xe2\x82</p>"));
    EXPECT_EQ(d.body()[0].text(), s("a\nb\nc"));
    EXPECT_EQ(d.body()[1].text(), s("\xEF\xBF\xBD\xEF\xBF\xBD"));
    // character references
    auto r = txt::html_document::parse(s("<p>&amp;&lt;&notin;&notit;&#x41;&#65;&#0;&#128;&#xD800;&AElig&nonexistent;"
                                         "<a title='&notit=1&amp;x=&lt'>"));
    EXPECT_EQ(r.body()[0].first_child().data(),
              s("&<\xE2\x88\x89\xC2\xAC" "it;AA\xEF\xBF\xBD\xE2\x82\xAC\xEF\xBF\xBD\xC3\x86&nonexistent;"));
    EXPECT_EQ(*r.root().elements(s("a"))[0].attribute(s("title")), s("&notit=1&x=<"));
    // the empty document, and the empty handles
    auto e = txt::html_document::parse(s(""));
    EXPECT_EQ(e.to_string(), s("<html><head></head><body></body></html>"));
    txt::html_document none;
    EXPECT_FALSE(bool(none.root()));
    EXPECT_EQ(none.to_string(), s(""));
    EXPECT_EQ(none.title(), s(""));
    txt::html_node n;
    EXPECT_EQ(n.size(), 0u);
    EXPECT_EQ(n.name(), s(""));
    EXPECT_EQ(n.text(), s(""));
    EXPECT_EQ(n.outer_html(), s(""));
    EXPECT_TRUE(n.elements().empty());
    // a document nested deeper than a thread's stack
    std::string deep;
    for (int i = 0; i < 100000; ++i) {
        deep += "<div>";
    }
    auto big = txt::html_document::parse(string(std::string_view(deep)));
    EXPECT_EQ(big.root().elements(s("div")).size(), 100000u);
    EXPECT_EQ(big.to_string().size(), 39u + 100000u * 11u);
    EXPECT_EQ(txt::sanitize_html(string(std::string_view(deep))).size(), 100000u * 11u);
}

TEST(Html_Tests, Sanitizer) {
    EXPECT_EQ(txt::sanitize_html(s("<p onclick=x style='color:red'>Hi<script>alert(1)</script><style>p{}</style>"
                                   "<a href='javascript:x' title=t>a</a><a href=http://x>b</a><img src=data:x alt=y>"
                                   "<unknown>z</unknown><!--c--><iframe src=x>f</iframe>")),
              s("<p>Hi<a title=\"t\">a</a><a href=\"http://x\">b</a><img alt=\"y\">z</p>"));
    // what a browser strips from a URL before its scheme does not hide one
    EXPECT_EQ(txt::sanitize_html(s("<a href=' java\nscript:x'>a</a><a href='JAVASCRIPT:x'>b</a><a href='/rel?x:y'>c</a>")),
              s("<a>a</a><a>b</a><a href=\"/rel?x:y\">c</a>"));
    txt::html_sanitizer_options o;
    o.nofollow = true;
    o.keep_comments = true;
    EXPECT_EQ(txt::sanitize_html(s("<a href=https://x rel=me>a</a>"), o),
              s("<a href=\"https://x\" rel=\"nofollow noopener noreferrer\">a</a>"));
    EXPECT_EQ(txt::sanitize_html(s("<!--a--b>-->x"), o), s("<!--a  b -->x"));
    txt::html_sanitizer_options custom;
    custom.elements = {s("b"), s("a")};
    custom.attributes = {s("*:class"), s("a:href"), s("b:onclick")};
    custom.url_schemes = {s("ftp")};
    custom.relative_urls = false;
    EXPECT_EQ(txt::sanitize_html(s("<p class=c><b class=d onclick=x>1</b><a href=ftp://x>2</a><a href=http://y>3</a>"
                                   "<a href=/z>4</a></p>"), custom),
              s("<b class=\"d\">1</b><a href=\"ftp://x\">2</a><a>3</a><a>4</a>"));   // never an event handler
    // escaped text and attribute values, a void element, a table repaired
    EXPECT_EQ(txt::sanitize_html(s("1 < 2 & <b title='\"'>x</b><br><table><td>c")),
              s("1 &lt; 2 &amp; <b title=\"&quot;\">x</b><br><table><tbody><tr><td>c</td></tr></tbody></table>"));
    EXPECT_EQ(txt::sanitize_html(s("")), s(""));
    EXPECT_EQ(txt::sanitize_html(s("<svg><script>x</script></svg><math>y</math>")), s(""));
}

// <template> opened 10 000 times and left open at the end of the file, alone,
// with a <div> and with a <tr> after each (in template, in body and in row at
// the end of file): the end of file is processed again for each template
// still open (13.2.6.4.18), by run()'s loop and not a call a level (DESIGN
// 545), on a thread of 128 KB, where it ended the process. The trees as
// html5lib's tests have them: each element inside the template content
// before it, an eof-in-template for each template
TEST(Html_Tests, TemplatesOpenAtTheEndOfAVeryDeepFileOnASmallStack) {
    constexpr size_t N = 10000;
    txt::html_options o;
    o.scripting = false;
    o.collect_errors = true;
    for (const char* inner : {"", "div", "tr"}) {
        std::string text;
        for (size_t i = 0; i < N; ++i) {
            text += "<template>";
            if (*inner) {
                text += "<" + std::string(inner) + ">";
            }
        }
        const string input(text);
        // parsed and walked on the thread: a handle lives on its own thread's stack
        small_stack::on_stack([&] {
            const txt::html_document d = txt::html_document::parse(input, o);
            size_t eof = 0;
            for (const auto& e : d.errors()) {
                eof += e.code == s("eof-in-template");
            }
            EXPECT_EQ(eof, N) << inner;
            EXPECT_EQ(d.body().size(), 0u) << inner;
            ASSERT_EQ(d.head().size(), 1u) << inner;
            txt::html_node t = d.head()[0];
            for (size_t i = 0; i < N; ++i) {
                ASSERT_EQ(t.name(), s("template")) << inner << " " << i;
                txt::html_node c = t.content();
                ASSERT_TRUE(bool(c)) << inner << " " << i;
                if (i + 1 == N && !*inner) {
                    EXPECT_EQ(c.size(), 0u);
                    break;
                }
                ASSERT_EQ(c.size(), 1u) << inner << " " << i;
                t = c[0];
                if (*inner) {
                    ASSERT_EQ(t.name(), s(inner)) << i;
                    if (i + 1 == N) {
                        EXPECT_EQ(t.size(), 0u);
                        break;
                    }
                    ASSERT_EQ(t.size(), 1u) << inner << " " << i;
                    t = t[0];
                }
            }
        }, 128 * 1024);
    }
    // two levels of each, in html5lib's format (the trees derived by hand
    // from 13.2.6.4.4, .7, .14 and .18)
    auto parse = [&](const char* t) { return tree(txt::html_document::parse(s(t), o)); };
    EXPECT_EQ(parse("<template><template>"),
              "| <html>\n|   <head>\n|     <template>\n|       content\n|         <template>\n|           content\n|   <body>\n");
    EXPECT_EQ(parse("<template><div><template><div>"),
              "| <html>\n|   <head>\n|     <template>\n|       content\n|         <div>\n|           <template>\n"
              "|             content\n|               <div>\n|   <body>\n");
    EXPECT_EQ(parse("<template><tr><template><tr>"),
              "| <html>\n|   <head>\n|     <template>\n|       content\n|         <tr>\n|           <template>\n"
              "|             content\n|               <tr>\n|   <body>\n");
}

#if !defined(_WIN32)
namespace {
    std::string hex(std::string_view t) {
        static const char* digits = "0123456789abcdef";
        std::string h;
        h.reserve(t.size() * 2);
        for (unsigned char c : t) {
            h += digits[c >> 4];
            h += digits[c & 15];
        }
        return h;
    }

    std::string unhex(std::string_view h) {
        if (h.rfind("error ", 0) == 0) {   // the helper's refusal, its message in hex
            return "error: " + unhex(h.substr(6));
        }
        std::string t;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            t += char(std::stoi(std::string(h.substr(i, 2)), nullptr, 16));
        }
        return t;
    }

    // Go's x/net/html oracle (tests/txt/go_html), built once in a module of
    // its own from the module cache, offline; "" without go or the module
    const std::string& go_html() {
        static const std::string path = [] {
            if (std::system("command -v go > /dev/null 2>&1") != 0) {
                return std::string();
            }
            const auto dir = sgcl_test::scratch_dir("txt_go_html");
            std::filesystem::copy_file(source_root() / "tests/txt/go_html/main.go", dir / "main.go");
            std::ofstream(dir / "go.mod") << "module sgclhtmloracle\n\ngo 1.23\n\nrequire golang.org/x/net v0.61.0\n";
            auto r = sgcl_test::run_capped("env GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off go build -o html_oracle .", 300, {.dir = dir, .merge_err = true});
            return r.status == 0 ? (dir / "html_oracle").string() : std::string();
        }();
        return path;
    }

    // Lines of queries answered by a program reading them on its standard
    // input (Go) or from a file (python3), each answer a line; nothing for a
    // run past its cap, a dropped query the test counts and fails on
    std::vector<std::string> ask(const std::string& program, const std::vector<std::string>& queries, bool from_file, bool& capped) {
        const auto dir = sgcl_test::scratch_dir("txt_html_ask");
        {
            std::ofstream q(dir / "queries.txt", std::ios::binary);
            for (const auto& x : queries) {
                q << x << "\n";
            }
        }
        const std::string file = "'" + (dir / "queries.txt").string() + "'";
        auto r = sgcl_test::run_capped(program + (from_file ? " " + file : " < " + file), 300);
        capped = r.capped;
        std::vector<std::string> out;
        std::istringstream lines(r.out);
        for (std::string l; std::getline(lines, l);) {
            out.push_back(l);
        }
        if (r.status != 0 || out.size() != queries.size()) {
            ADD_FAILURE() << program << ": status " << r.status << ", " << out.size() << " answers to " << queries.size() << "\n" << r.err;
        }
        return out;
    }

    // Documents of the forms a serialization must keep, beside html5lib's
    const char* const Forms[] = {
        "<!DOCTYPE html><p>a<br>b<img src=x alt='a\"b'><input value='&amp;'><hr><wbr><area><col><embed><link><meta><source><track>",
        "<script>if (a < b && c) {} </b> <!-- x --></script><style>p > q { content: \"&amp;\" }</style>",
        "<body><xmp><b>x</b> &amp;</xmp><iframe><b>&lt;</b></iframe><noembed><b></noembed><noframes><b>&amp;</noframes>",
        "<title>&lt;b&gt; &amp; x</title><textarea>&lt;/textarea&gt; <b> &amp;</textarea>",
        "<body><noscript><b>x</b> &amp;</noscript>",
        "<p title='a\"b&c<d>e&nbsp;' data-x=\"'\" data-y='&amp;amp;' data-z='&lt;&gt;' data-e='' data-nbsp='\xC2\xA0'>x</p>",
        "<!--a--><!-- -- --><p><!--x--><!----><!--a-b--><!--<p>--></p>",
        "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"http://www.w3.org/TR/xhtml1/DTD/xhtml1-strict.dtd\"><p>",
        "<svg viewBox='0 0 1 1' xlink:href='u' xml:lang='pl'><foreignObject><p>x</p></foreignObject><circle/><![CDATA[a<b&c]]>"
        "<desc><b>d</b></desc></svg><math><mi>x</mi><annotation-xml encoding='text/html'><p>y</p></annotation-xml><mtext><b>z</b></mtext></math>",
        "&lt;p&gt;not a tag&lt;/p&gt; &amp;amp; &lt;!--x--&gt; a < b > c &amp; d \xC2\xA0 e",
        "<pre>\n\nx</pre><textarea>\n\ny</textarea><listing>\n\nz</listing><pre>\nw</pre>",
        "<template><tr><td>a</td></tr></template><template><template><b>x</b></template></template>",
        "<table><caption>c</caption><colgroup><col></colgroup><tbody><tr><th>h</th><td>d</td></tr></tbody></table>",
        "<ul><li>a<li>b</ul><dl><dt>t<dd>d</dl><select><option>a<option selected>b</select>",
        "<a href='/u?a=1&b=2&amp;c=3'>link</a><button>b</button><form><input name=q></form>",
        "<p>\xE2\x80\x8B \xF0\x9F\x98\x80 \xEF\xBF\xBD &#0; &#x1F600;</p>",
    };

    // The tokens of a node as tests/txt/html_tokens.py prints them, from
    // the tree the serialization was written from: a start tag and its
    // attributes in order, the children (a template's content), an end tag
    // unless the element is void (an HTML element the serialization writes
    // without one), texts joined
    void tokens(std::string& out, std::string& text, const txt::html_node& n) {
        auto lower = [](std::string t) {
            for (char& c : t) {
                c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
            }
            return t;
        };
        auto flush = [&] {
            if (!text.empty()) {
                out += "T" + hex(text) + "\n";
                text.clear();
            }
        };
        switch (n.kind()) {
            case txt::html_node_kind::element: {
                flush();
                const std::string name = lower(std::string(n.name().as_string_view()));
                out += "S" + name;
                for (const auto& a : n.attributes()) {
                    out += " " + lower(std::string(a.name.as_string_view())) + "=" + hex(a.value.as_string_view());
                }
                out += "\n";
                const txt::html_node inner = n.content() ? n.content() : n;
                for (size_t k = 0; k < inner.size(); ++k) {
                    tokens(out, text, inner[k]);
                }
                static const char* const voids[] = {"area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr", "img",
                                                    "input", "keygen", "link", "meta", "param", "source", "track", "wbr"};
                const bool is_void = n.ns() == txt::html_namespace::html && std::find(std::begin(voids), std::end(voids), name) != std::end(voids);
                if (!is_void) {
                    flush();
                    out += "E" + name + "\n";
                }
                break;
            }
            case txt::html_node_kind::text:
                text += std::string(n.data().as_string_view());
                break;
            case txt::html_node_kind::comment:
                flush();
                out += "C" + hex(n.data().as_string_view()) + "\n";
                break;
            case txt::html_node_kind::doctype:
                flush();
                out += "D" + hex("DOCTYPE " + std::string(n.data().as_string_view())) + "\n";
                break;
            default:
                break;
        }
    }

    std::string tokens_of(const txt::html_document& d) {
        std::string out, text;
        for (size_t k = 0; k < d.root().size(); ++k) {
            tokens(out, text, d.root()[k]);
        }
        if (!text.empty()) {
            out += "T" + hex(text) + "\n";
        }
        if (!out.empty()) {
            out.pop_back();   // the lines joined as the helper joins them
        }
        return out;
    }

    // Every element of a document, those of templates' contents too
    sgcl::vector<txt::html_node> all_elements(const txt::html_document& d) {
        sgcl::vector<txt::html_node> out, stack;   // managed: a node holds a tracked word
        stack.push_back(d.root());
        while (!stack.empty()) {
            const txt::html_node n = stack.back();
            stack.pop_back();
            if (n.kind() == txt::html_node_kind::element) {
                out.push_back(n);
            }
            if (n.content()) {
                stack.push_back(n.content());
            }
            for (size_t k = 0; k < n.size(); ++k) {
                stack.push_back(n[k]);
            }
        }
        return out;
    }

    bool has_plaintext(const txt::html_document& d) {
        for (const auto& e : all_elements(d)) {
            if (e.ns() == txt::html_namespace::html && e.name() == string("plaintext")) {
                return true;
            }
        }
        return false;
    }

    // Whether a pre, textarea or listing element's text starts with a line
    // feed: the serialization writes it as the only one after the start tag,
    // and a parser drops it there
    bool has_leading_feed(const txt::html_document& d) {
        for (const auto& e : all_elements(d)) {
            const std::string name(e.name().as_string_view());
            if (e.ns() == txt::html_namespace::html && (name == "pre" || name == "textarea" || name == "listing") && e.size() > 0 &&
                e[0].kind() == txt::html_node_kind::text && e[0].data().as_string_view().starts_with('\n')) {
                return true;
            }
        }
        return false;
    }
}

// Every document of html5lib's tests (tests/txt/html_vectors.h) and the
// forms above parsed here, serialized by to_string(), and the text parsed by
// Go's x/net/html: its tree is the tree the text was written from. Where it
// is not, the case is named, not passed over: Go's tree of the document
// itself already differs from this one (the parsers disagree; no matter of
// the serialization), or the tree does not come back through Go's own text
// either (Go parses, renders and parses again: the specification's note,
// "It is possible that the output of this algorithm, if parsed with an HTML
// parser, will not return the original tree structure"); a pre, textarea or
// listing whose text starts with a line feed (the specification, 13.3: "For
// historical reasons, this algorithm does not roundtrip an initial U+000A
// (LF) character in pre, textarea, or listing elements"; a parser drops the
// first line feed after the start tag, and the serialization writes none
// more); plaintext, whose end tag the serialization writes and a parser
// reads as its text. Any other difference fails
TEST(Html_Tests, TheSerializationReadByGo) {
    if (go_html().empty()) {
        GTEST_SKIP() << "no go, or no golang.org/x/net v0.61.0 in the module cache: Go's parser reads the serialization";
    }
    std::vector<std::string> documents;
    for (const auto& v : HtmlVectors) {
        documents.emplace_back(v.document, v.size);
    }
    for (const char* f : Forms) {
        documents.emplace_back(f);
    }
    std::vector<std::string> queries, trees;
    for (const auto& doc : documents) {
        const auto d = txt::html_document::parse(string(std::string_view(doc)));
        trees.push_back(tree(d));
        queries.push_back("d " + hex(d.to_string().as_string_view()));
        queries.push_back("d " + hex(doc));
        queries.push_back("r " + hex(doc));
    }
    bool capped = false;
    const auto answers = ask(go_html(), queries, false, capped);
    ASSERT_FALSE(capped) << "a dropped query: Go's parser past its cap of 300 s";
    ASSERT_EQ(answers.size(), queries.size());
    size_t same = 0, parsers_differ = 0, not_round_trip = 0, leading_feed = 0, plaintext = 0, bad = 0;
    for (size_t i = 0; i < documents.size(); ++i) {
        const std::string of_text = unhex(answers[3 * i]), of_doc = unhex(answers[3 * i + 1]), go_again = unhex(answers[3 * i + 2]);
        if (of_text == trees[i]) {
            ++same;
            continue;
        }
        const auto d = txt::html_document::parse(string(std::string_view(documents[i])));
        if (of_doc != trees[i]) {
            ++parsers_differ;
        } else if (go_again != of_doc) {
            ++not_round_trip;
        } else if (has_leading_feed(d)) {
            ++leading_feed;
        } else if (has_plaintext(d)) {
            // the specification's serialization writes plaintext's end tag
            // and what follows it, which a parser reads as plaintext's text;
            // Go's renderer stops at the element instead
            ++plaintext;
        } else if (++bad <= 10) {
            ADD_FAILURE() << "the serialization read by Go is another tree:\n" << documents[i] << "\n--- written\n"
                          << std::string(d.to_string().as_string_view()) << "\n--- tree here\n" << trees[i] << "--- Go's tree of the text\n" << of_text;
        }
    }
    std::printf("[ Go x/net/html ] %zu documents: %zu read back as their tree; %zu where the parsers disagree on the document "
                "itself, %zu whose tree Go's own text does not bring back, %zu with a leading line feed in pre, textarea or "
                "listing, %zu with plaintext; %zu other; 0 dropped queries\n",
                documents.size(), same, parsers_differ, not_round_trip, leading_feed, plaintext, bad);
    EXPECT_EQ(bad, 0u);
    EXPECT_GT(same, documents.size() * 9 / 10);
}

// The same documents parsed without scripting (python3's tokenizer has
// none: noscript is markup to it), serialized, and the text tokenized by
// python3's html.parser: the tokens it reads are the tree's. Names compared
// in lower case (html.parser lowers them, as the tokenizer of the
// specification does; the tree builder's case of foreign names is not the
// tokenizer's). Where they differ, the case is named: the tree holds what a
// tokenizer reads otherwise in any text (plaintext, whose end tag is
// text to a reader; an attribute name or a tag name holding `"`, `'`, `<`,
// `=` or `/`, a comment holding `--!>` or ending in `-`, which the
// serialization writes as they are), or python3's html.parser departs from
// the specification's tokenizer; any other difference fails
TEST(Html_Tests, TheSerializationTokenizedByPython) {
    if (std::system("command -v python3 > /dev/null 2>&1") != 0) {
        GTEST_SKIP() << "no python3: its html.parser reads the serialization";
    }
    txt::html_options o;
    o.scripting = false;
    std::vector<std::string> documents;
    for (const auto& v : HtmlVectors) {
        documents.emplace_back(v.document, v.size);
    }
    for (const char* f : Forms) {
        documents.emplace_back(f);
    }
    std::vector<std::string> queries, want;
    for (const auto& doc : documents) {
        const auto d = txt::html_document::parse(string(std::string_view(doc)), o);
        queries.push_back(hex(d.to_string().as_string_view()));
        want.push_back(tokens_of(d));
    }
    bool capped = false;
    const auto answers = ask("python3 -I '" + (source_root() / "tests/txt/html_tokens.py").string() + "'", queries, true, capped);
    ASSERT_FALSE(capped) << "a dropped query: python3 past its cap of 300 s";
    ASSERT_EQ(answers.size(), queries.size());
    size_t same = 0, named = 0, bad = 0;
    for (size_t i = 0; i < documents.size(); ++i) {
        if (answers[i] != "error" && unhex(answers[i]) == want[i]) {
            ++same;
            continue;
        }
        const auto d = txt::html_document::parse(string(std::string_view(documents[i])), o);
        const std::string written(d.to_string().as_string_view());
        bool odd = has_plaintext(d);
        for (const auto& e : all_elements(d)) {
            odd = odd || std::string(e.name().as_string_view()).find_first_of("\"'<=/") != std::string::npos;
            for (const auto& a : e.attributes()) {
                odd = odd || std::string(a.name.as_string_view()).find_first_of("\"'<=/") != std::string::npos;
            }
        }
        odd = odd || written.find("--!>") != std::string::npos || written.find("--->") != std::string::npos;
        // html.parser has no tree builder: an element of svg or math named
        // as an HTML element whose text is raw (title, style, ...) is raw
        // text to it; and no script data escaped states: script text holding
        // <!-- ends at the first </script> for it
        for (const auto& e : all_elements(d)) {
            const std::string name(e.name().as_string_view());
            for (const char* raw : {"script", "style", "title", "textarea", "xmp", "iframe", "noembed", "noframes", "plaintext", "noscript"}) {
                odd = odd || (e.ns() != txt::html_namespace::html && name == raw);
            }
            odd = odd || (e.ns() == txt::html_namespace::html && name == "script" &&
                          std::string(e.text().as_string_view()).find("<!--") != std::string::npos);
        }
        if (odd) {
            ++named;
        } else if (++bad <= 10) {
            ADD_FAILURE() << "python3's html.parser read other tokens:\n" << documents[i] << "\n--- written\n" << written << "\n--- tokens of the tree\n"
                          << want[i] << "\n--- python3's\n" << (answers[i] == "error" ? answers[i] : unhex(answers[i]));
        }
    }
    std::printf("[ python3 html.parser ] %zu documents: %zu tokenized as their tree; %zu of the named forms; %zu other; 0 dropped queries\n",
                documents.size(), same, named, bad);
    EXPECT_EQ(bad, 0u);
}

// sanitize_html's output read by Go's parser as a fragment of a body: the
// tree the library reads of the same text (what the sanitizer decided is
// what a browser's parser builds: no mutation on the way, mXSS), and
// nothing in it the sanitizer refuses by default — no script, style,
// iframe, object, embed, svg or math element, no event handler, no
// javascript: URL. Over html5lib's documents, the forms above and texts
// built to mutate when parsed again
TEST(Html_Tests, TheSanitizedTextReadByGo) {
    if (go_html().empty()) {
        GTEST_SKIP() << "no go, or no golang.org/x/net v0.61.0 in the module cache: Go's parser reads the sanitized text";
    }
    std::vector<std::string> inputs;
    for (const auto& v : HtmlVectors) {
        inputs.emplace_back(v.document, v.size);
    }
    for (const char* f : Forms) {
        inputs.emplace_back(f);
    }
    for (const char* m : {"<noscript><p title=\"</noscript><img src=x onerror=alert(1)>\">",
                          "<math><mtext><table><mglyph><style><img src=x onerror=alert(1)>",
                          "<svg></p><style><a id=\"</style><img src=1 onerror=alert(1)>\">",
                          "<form><math><mtext></form><form><mglyph><style></math><img src onerror=alert(1)>",
                          "<textarea><img title=\"</textarea><img src=x onerror=alert(1)>\"></textarea>",
                          "<!--<img src=x onerror=alert(1)>--><p>a</p>",
                          "<a href=\"jav&#x09;ascript:alert(1)\">x</a><a href=\"&#106;avascript:x\">y</a>",
                          "<listing>&lt;img src=x onerror=alert(1)&gt;</listing>",
                          "<p>a<table><td>b<p>c</table>d",
                          "<b><p>a</b>b</p>",
                          "<xmp><b>x</xmp><title><b>y</title>"}) {
        inputs.emplace_back(m);
    }
    std::vector<std::string> queries, trees;
    for (const auto& in : inputs) {
        const string out = txt::sanitize_html(string(std::string_view(in)));
        trees.push_back(tree(txt::html_document::parse_fragment(out)));
        queries.push_back("f " + hex(out.as_string_view()));
    }
    bool capped = false;
    const auto answers = ask(go_html(), queries, false, capped);
    ASSERT_FALSE(capped) << "a dropped query: Go's parser past its cap of 300 s";
    ASSERT_EQ(answers.size(), queries.size());
    size_t same = 0, bad = 0, refused = 0;
    for (size_t i = 0; i < inputs.size(); ++i) {
        const std::string go = unhex(answers[i]);
        if (go == trees[i]) {
            ++same;
        } else if (++bad <= 10) {
            ADD_FAILURE() << "the sanitized text read by Go is another tree:\n" << inputs[i] << "\n--- sanitized\n"
                          << std::string(txt::sanitize_html(string(std::string_view(inputs[i]))).as_string_view()) << "\n--- tree here\n"
                          << trees[i] << "--- Go's\n" << go;
        }
        // Go's tree, line by line: an element (<name>), an attribute
        // (name="value"), a text ("...") or a comment
        std::istringstream ls(go);
        for (std::string l; std::getline(ls, l);) {
            const size_t at = l.find_first_not_of("| ");
            if (l.rfind("| ", 0) != 0 || at == std::string::npos || l[at] == '"') {   // a text, or a text's next line
                continue;
            }
            std::string item = l.substr(at);
            for (char& c : item) {
                c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
            }
            bool forbidden = false;
            for (const char* e : {"<script>", "<style>", "<iframe>", "<object>", "<embed>", "<frame>", "<svg ", "<math "}) {
                forbidden = forbidden || item.rfind(e, 0) == 0;
            }
            const size_t eq = item.find("=\"");
            if (item[0] != '<' && eq != std::string::npos) {
                forbidden = forbidden || item.rfind("on", 0) == 0 || item.find("javascript:", eq) != std::string::npos;
            }
            if (forbidden) {
                ++refused;
                ADD_FAILURE() << "Go reads " << l << " in the sanitized text of\n" << inputs[i] << "\n" << go;
            }
        }
    }
    std::printf("[ Go x/net/html ] %zu sanitized texts: %zu read as the tree here, %zu other, %zu holding what the sanitizer refuses; "
                "0 dropped queries\n",
                inputs.size(), same, bad, refused);
    EXPECT_EQ(bad, 0u);
}
#endif
