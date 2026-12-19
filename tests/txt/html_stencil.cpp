//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::html_stencil against Go's html/template: the templates of
// tests/txt/html_stencil_vectors.h (tools/html_stencil_vectors.py), written as
// Go writes them and refused where Go refuses them; then the boundaries.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/txt/html_stencil_data.h>
#include <tests/txt/html_stencil_vectors.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    string s(const char* t) {
        return string(t);
    }

    string page(const char* source, const txt::value& data) {
        auto t = txt::html_stencil::parse(string(source));
        return t ? t->render(data) : string("ERROR");
    }
}

TEST(HtmlStencil_Tests, GoVectors) {
    size_t bad = 0;
    for (const auto& v : HtmlStencilVectors) {
        auto t = txt::html_stencil::parse(s(v.source));
        bool ok;
        std::string got;
        if (!t) {
            ok = v.page == nullptr;
            got = "ERROR " + std::string(t.error().message().as_string_view());
        } else {
            got = std::string(t->render(html_stencil_data::parse(v.data)).as_string_view());
            ok = v.page && got == std::string(v.page, v.page_size);
        }
        if (!ok && ++bad <= 20) {
            ADD_FAILURE() << v.source << " | " << v.data << "\n  got  " << got << "\n  want "
                          << (v.page ? v.page : "ERROR");
        }
    }
    EXPECT_EQ(bad, 0u) << "of " << std::size(HtmlStencilVectors);
}

TEST(HtmlStencil_Tests, Contexts) {
    txt::object d{{"url", "javascript:alert(1)"}, {"title", "\" onmouseover=\"x"}, {"name", "<b>"},
                  {"user", txt::object{{"id", 7}, {"name", "Ada"}}}};
    EXPECT_EQ(page(R"(<a href="{{ url }}" title="{{ title }}">{{ name }}</a>)", d),
              s(R"(<a href="#ZgotmplZ" title="&#34; onmouseover=&#34;x">&lt;b&gt;</a>)"));
    // an object in a script: JSON, in the order its fields were set
    EXPECT_EQ(page("<script>var user = {{ user }};</script>", d), s(R"(<script>var user = {"id":7,"name":"Ada"};</script>)"));
    EXPECT_EQ(page("<script>var n = {{ user.id }};</script>", d), s("<script>var n =  7 ;</script>"));
    // the bare names of stencil work as Go's dotted ones
    EXPECT_EQ(page("<p title={{ name }}>", d), s("<p title=&lt;b&gt;>"));
    EXPECT_EQ(page("{{ range user }}<li>{{ key }}={{ value }}</li>{{ end }}", d), s("<li>id=7</li><li>name=Ada</li>"));
    // stencil's specifications are kept: the text they write is escaped
    EXPECT_EQ(page("<b>{{ name:>5 }}</b>", d), s("<b>  &lt;b&gt;</b>"));
    // trusted values
    EXPECT_EQ(page("{{ name | safe_html }}", d), s("<b>"));
    EXPECT_EQ(page("<a title=\"{{ name | safe_html }}\">", d), s("<a title=\"\">"));    // tags stripped in an attribute
    EXPECT_EQ(page("<a href=\"{{ url | safe_url }}\">", d), s("<a href=\"javascript:alert%281%29\">"));
    EXPECT_EQ(page("<script>{{ url | safe_js }}</script>", d), s("<script>javascript:alert(1)</script>"));
    EXPECT_EQ(page("<a {{ title | safe_attr }}>", txt::object{{"title", "x=1"}}), s("<a x=1>"));
    EXPECT_EQ(page("<p style=\"color: {{ c | safe_css }}\">", txt::object{{"c", "rgb(1,2,3)"}}),
              s("<p style=\"color: rgb(1,2,3)\">"));
    // a trusted value is not trusted in another context
    EXPECT_EQ(page("<a href=\"{{ url | safe_html }}\">", d), s("<a href=\"#ZgotmplZ\">"));
    // comments in the template's text are dropped
    EXPECT_EQ(page("a<!-- {{ name }} -->b<script>/* c */x // d\n</script><style>/* e */p{}</style>", d),
              s("ab<script> x \n</script><style> p{}</style>"));
    // nothing, and a missing name
    EXPECT_EQ(page("<a title=\"{{ nothing }}\">{{ missing }}</a>", d), s("<a title=\"\"></a>"));
}

TEST(HtmlStencil_Tests, Refused) {
    struct Bad {
        const char* source;
        size_t line;
    };
    const Bad cases[] = {
        {"{{ if b }}<a href=\"{{ else }}<b>{{ end }}", 1},     // branches in different contexts
        {"{{ if b }}<script>{{ end }}x", 1},
        {"{{ range l }}<a href=\"{{ end }}", 1},               // a loop that does not come back to where it began
        {"<a href=\"{{ u }}", 1},                               // the end inside an attribute
        {"line one\n<script>{{ u }}", 2},                       // ... inside a script
        {"<script>var r = /[{{ u }}]/;</script>", 1},           // a field in a character class
        {"<a \"x\">", 1},                                       // a quote where a name was expected
        {"<a href=x\"y>", 1},                                   // a quote in an unquoted value
        {"<script>{{ if b }}x = 1{{ else }}return{{ end }} /2/</script>", 1},   // a slash nobody can read
        {"{{ if b }}<a href=\"/x?{{ else }}<a href=\"/x/{{ end }}{{ u }}\">", 1},   // a URL part nobody can tell
    };
    for (const auto& b : cases) {
        auto t = txt::html_stencil::parse(s(b.source));
        ASSERT_FALSE(t.has_value()) << b.source;
        EXPECT_EQ(t.error().line(), b.line) << b.source << ": " << t.error().message();
        EXPECT_FALSE(t.error().message().empty());
    }
    // what stencil refuses is refused the same
    EXPECT_FALSE(txt::html_stencil::parses(s("{{ if }}")));
    EXPECT_THROW(txt::html_stencil(s("<a href=\"{{ u }}")), bad_expected_access<txt::stencil_error>);
    EXPECT_TRUE(txt::html_stencil::parses(s("<p>{{ x }}</p>")));
}

TEST(HtmlStencil_Tests, Boundaries) {
    // the empty template, the default one
    EXPECT_EQ(page("", txt::object{}), s(""));
    txt::html_stencil none;
    EXPECT_EQ(none.render(txt::object{}), s(""));
    EXPECT_EQ(none.source(), s(""));
    // a page longer than the first room of a render, values escaped across its growth
    std::string big;
    for (int i = 0; i < 300; ++i) {
        big += "<p title=\"{{ x }}\">{{ x }}</p>";
    }
    txt::html_stencil t{string(std::string_view(big))};
    string out = t.render(txt::object{{"x", "<&>"}});
    std::string want;
    for (int i = 0; i < 300; ++i) {
        want += "<p title=\"&lt;&amp;&gt;\">&lt;&amp;&gt;</p>";
    }
    EXPECT_EQ(std::string(out.as_string_view()), want);
    // render_to: what fits, and the whole size
    char room[8];
    size_t n = t.render_to(span<char>(room, sizeof room), txt::object{{"x", "<&>"}});
    EXPECT_EQ(n, want.size());
    EXPECT_EQ(std::string(room, sizeof room), want.substr(0, sizeof room));
    // a functions table of the caller's keeps the safe_ functions
    txt::stencil_functions f;
    f.add(string("twice"), [](const txt::value& v, span<const txt::value>) {
        return txt::value(v.to_string() + v.to_string());
    });
    auto custom = txt::html_stencil::parse(s("{{ x | twice }}|{{ x | twice | safe_html }}"), f);
    ASSERT_TRUE(custom.has_value());
    EXPECT_EQ(custom->render(txt::object{{"x", "<"}}), s("&lt;&lt;|<<"));
    // the source is kept
    EXPECT_EQ(custom->source(), s("{{ x | twice }}|{{ x | twice | safe_html }}"));
}

TEST(HtmlStencil_Tests, SharedAcrossThreads) {
    txt::html_stencil t(s("<a href=\"/u/{{ id }}\" title=\"{{ name }}\">{{ name }}</a>"));
    std::atomic<size_t> wrong{0};
    std::vector<std::thread> threads;
    for (int k = 0; k < 4; ++k) {
        threads.emplace_back([&t, &wrong] {
            for (int i = 0; i < 1000; ++i) {
                string got = t.render(txt::object{{"id", i}, {"name", "<x>"}});
                string want(std::string_view("<a href=\"/u/" + std::to_string(i) +
                                             "\" title=\"&lt;x&gt;\">&lt;x&gt;</a>"));
                wrong += got != want;
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(wrong.load(), 0u);
}

//------------------------------------------------------------------------------
// The audit's findings (DESIGN 540, P5: txt-markup 1, 2, 3, 12, 14-18, 20, 21)
//------------------------------------------------------------------------------
namespace {
    // the reason a source is refused for, or "" where it parses
    std::string refusal(const std::string& source) {
        auto t = txt::html_stencil::parse(string(std::string_view(source)));
        return t ? std::string() : std::string(t.error().message().as_string_view());
    }
}

TEST(HtmlStencil_Tests, AFieldInAnEventHandlersNameKeepsTheHandlersEscaping) {
    // Go's "dynamic attribute name": the field finishes on, and the value
    // stays a script, written as JSON (txt-markup 1)
    EXPECT_EQ(page(R"~(<img on{{ ev }}="alert({{ v }})">)~", txt::object{{"ev", "load"}, {"v", "1)"}}),
              s(R"~(<img onload="alert(&#34;1)&#34;)">)~"));
    // a name the text continues after an action keeps the kind its start gave
    EXPECT_EQ(page(R"~(<a on{{/* c */}}click="f({{ v }})">)~", txt::object{{"v", "x"}}),
              s(R"~(<a onclick="f(&#34;x&#34;)">)~"));
    // a URL name continued is still read as a URL
    EXPECT_EQ(page(R"(<a href{{ x }}="{{ u }}">)", txt::object{{"x", "x"}, {"u", "javascript:y"}}),
              s(R"(<a hrefx="#ZgotmplZ">)"));
}

TEST(HtmlStencil_Tests, ANameOfNoKindIsNotFinishedByWhatComesAfterIt) {
    const char* message = "a field inside an attribute's name that something before it began";
    const char* text = "the template's text continues an attribute's name that something before it began";
    EXPECT_EQ(refusal(R"(<a hr{{ x }}="{{ y }}">)"), message);              // hr + ef
    EXPECT_EQ(refusal(R"(<a {{ a }}{{ b }}="{{ y }}">)"), message);         // o + nclick from two fields
    EXPECT_EQ(refusal(R"(<script type{{ x }}="module">{{ y }}</script>)"), message);
    EXPECT_EQ(refusal(R"(<p {{ n }}nload="{{ v }}">)"), text);              // a field's o + nload
    EXPECT_EQ(refusal(R"(<a o{{/* c */}}nclick="{{ v }}">)"), text);
    EXPECT_EQ(refusal(R"(<a o{{ if b }}{{ end }}nclick="{{ v }}">)"), text);
    // what stays allowed: a name of its own, trusted attributes side by side,
    // a name ended by the text before a block
    EXPECT_EQ(page(R"(<a href="x" {{ n }}>)", txt::object{{"n", "title"}}), s(R"(<a href="x" title>)"));
    EXPECT_EQ(page("<a {{ a | safe_attr }}{{ b | safe_attr }}>", txt::object{{"a", "x=1 "}, {"b", "y=2"}}),
              s("<a x=1 y=2>"));
    EXPECT_EQ(page(R"(<input checked{{ if b }} disabled{{ end }}>)", txt::object{{"b", true}}),
              s("<input checked disabled>"));
    EXPECT_EQ(page(R"(<p {{ n }}="{{ v }}">)", txt::object{{"n", "Title"}, {"v", "x"}}), s(R"(<p title="x">)"));
    // after a -, the filtered data cannot make the name special: data-{{ k }}, aria-{{ k }}
    EXPECT_EQ(page(R"(<a data-{{ k }}="{{ v }}">)", txt::object{{"k", "id"}, {"v", "1"}}), s(R"(<a data-id="1">)"));
    EXPECT_EQ(page(R"(<a data-{{ k }}="{{ v }}">)", txt::object{{"k", "src"}, {"v", "1"}}),
              s(R"(<a data-ZgotmplZ="1">)"));
    EXPECT_EQ(page(R"(<a aria-{{ k }}="x">)", txt::object{{"k", "label"}}), s(R"(<a aria-label="x">)"));
    EXPECT_EQ(refusal(R"(<a data-{{ k }}-x="1">)"), text);
    EXPECT_EQ(refusal(R"(<a dat{{ k }}="1">)"), message);
    EXPECT_EQ(refusal(R"(<a xmlns:{{ k }}="1">)"), message);       // xmlns:x is a URL, xmlns: is not
}

TEST(HtmlStencil_Tests, EveryFieldAtTheStartOfAUrlIsFiltered) {
    // a missing or empty first field leaves the second at the start (txt-markup 2)
    EXPECT_EQ(page(R"(<a href="{{ a }}{{ b }}">x</a>)", txt::object{{"b", "javascript:alert(1)"}}),
              s(R"(<a href="#ZgotmplZ">x</a>)"));
    EXPECT_EQ(page(R"(<a href="{{ a }}{{ b }}">x</a>)", txt::object{{"a", ""}, {"b", "javascript:alert(1)"}}),
              s(R"(<a href="#ZgotmplZ">x</a>)"));
    EXPECT_EQ(page(R"(<a href="{{ a }}{{ b }}">x</a>)", txt::object{{"a", "javascript"}, {"b", ":alert(1)"}}),
              s(R"(<a href="javascript#ZgotmplZ">x</a>)"));
    EXPECT_EQ(page(R"(<a href="{{ a }}{{ b }}">x</a>)", txt::object{{"a", "/x/"}, {"b", "page.html"}}),
              s(R"(<a href="/x/page.html">x</a>)"));
    // the template's text moves the part on, as before
    EXPECT_EQ(page(R"(<a href="{{ a }}/{{ b }}">x</a>)", txt::object{{"b", "javascript:x"}}),
              s(R"(<a href="/javascript:x">x</a>)"));
    // a CSS string read as a URL, the same
    EXPECT_EQ(page(R"(<style>p { background: "{{ a }}{{ b }}" }</style>)", txt::object{{"b", "javascript:x"}}),
              s(R"(<style>p { background: "#ZgotmplZ" }</style>)"));
}

TEST(HtmlStencil_Tests, ANameFromDataIsNoneOfTheUnsafeOnes) {
    // Go's contentTypeUnsafe (txt-markup 3)
    for (const char* name : {"type", "TYPE", "content", "rel", "value", "method", "form", "formmethod", "enctype",
                             "sandbox", "charset", "async", "defer", "pattern", "language", "crossorigin",
                             "novalidate", "keytype", "challenge", "formenctype", "formnovalidate"}) {
        EXPECT_EQ(page(R"(<p {{ n }}="x">)", txt::object{{"n", name}}), s(R"(<p ZgotmplZ="x">)")) << name;
    }
    for (const char* name : {"title", "class", "id", "alt", "typex", "values"}) {
        std::string want = std::string("<p ") + name + "=\"x\">";
        EXPECT_EQ(page(R"(<p {{ n }}="x">)", txt::object{{"n", name}}), string(std::string_view(want))) << name;
    }
    // a second type of a script's, which the browser would not read, cannot run a template's body
    EXPECT_EQ(page(R"(<script {{ n }}="{{ v }}" type="text/x-template">{{ body }}</script>)",
                   txt::object{{"n", "type"}, {"v", ""}, {"body", "alert(1)"}}),
              s(R"(<script ZgotmplZ="" type="text/x-template">alert(1)</script>)"));
}

TEST(HtmlStencil_Tests, ABackslashOrTwoDashesInACssValueAreRefused) {
    // Go's cssValueFilter (txt-markup 12): red\ would escape the template's }
    auto css = [](const char* c) { return page("<style>p{color:{{ c }}}</style>", txt::object{{"c", c}}); };
    EXPECT_EQ(css("red\\\\"), s("<style>p{color:ZgotmplZ}</style>"));
    EXPECT_EQ(css("red\\5c"), s("<style>p{color:ZgotmplZ}</style>"));
    EXPECT_EQ(css("red\\5c "), s("<style>p{color:ZgotmplZ}</style>"));
    EXPECT_EQ(css("a--b"), s("<style>p{color:ZgotmplZ}</style>"));
    EXPECT_EQ(css("red"), s("<style>p{color:red}</style>"));
    EXPECT_EQ(css("-1px"), s("<style>p{color:-1px}</style>"));
    EXPECT_EQ(css("red\\"), s("<style>p{color:red}</style>"));   // a lone backslash at the end is dropped
}

TEST(HtmlStencil_Tests, AValueThatHoldsItselfIsNullInAScript) {
    // under two names: walked 2^64 times before (txt-markup 14)
    txt::object o;
    o.set("a", o);
    o.set("b", o);
    EXPECT_EQ(page("<script>var x = {{ o }};</script>", txt::object{{"o", o}}),
              s(R"(<script>var x = {"a":null,"b":null};</script>)"));
    EXPECT_EQ(page(R"~(<a onclick="f({{ o }})">)~", txt::object{{"o", o}}),
              s(R"~(<a onclick="f({&#34;a&#34;:null,&#34;b&#34;:null})">)~"));
    // a ring through a list
    txt::object holder;
    vector<txt::value> items;
    items.push_back(holder);
    holder.set("l", txt::list(items));
    EXPECT_EQ(page("<script>var x = {{ h }};</script>", txt::object{{"h", holder}}),
              s(R"(<script>var x = {"l":[null]};</script>)"));
    // a deep value that is no ring: whole to MaxValueDepth levels, null past them
    txt::value deep(7);
    for (int i = 0; i < 64; ++i) {
        vector<txt::value> one;
        one.push_back(deep);
        deep = txt::list(one);
    }
    std::string whole = "<script>var x = " + std::string(64, '[') + "7" + std::string(64, ']') + ";</script>";
    EXPECT_EQ(page("<script>var x = {{ d }};</script>", txt::object{{"d", deep}}), string(std::string_view(whole)));
    vector<txt::value> one;
    one.push_back(deep);
    std::string past = "<script>var x = " + std::string(64, '[') + "null" + std::string(64, ']') + ";</script>";
    EXPECT_EQ(page("<script>var x = {{ d }};</script>", txt::object{{"d", txt::list(one)}}),
              string(std::string_view(past)));
    // the same object twice side by side is no ring
    txt::object leaf{{"a", 1}};
    EXPECT_EQ(page("<script>var x = {{ t }};</script>", txt::object{{"t", txt::object{{"x", leaf}, {"y", leaf}}}}),
              s(R"(<script>var x = {"x":{"a":1},"y":{"a":1}};</script>)"));
}

TEST(HtmlStencil_Tests, ASlashAfterAMinusOrALessThanBeginsAPattern) {
    // a binary - or < is followed by an expression (txt-markup 15)
    auto data = txt::object{{"v", "/,alert(1),/"}, {"n", 2}};
    EXPECT_EQ(page("<script>x = a - /{{ v }}/;</script>", data),
              s(R"(<script>x = a - /\/,alert\(1\),\//;</script>)"));
    EXPECT_EQ(page("<script>x = a < /{{ v }}/;</script>", data),
              s(R"(<script>x = a < /\/,alert\(1\),\//;</script>)"));
    EXPECT_EQ(page("<script>x = a -/{{ v }}/;</script>", data),
              s(R"(<script>x = a -/\/,alert\(1\),\//;</script>)"));
    // a postfix -- or ++ ends an expression: a division
    EXPECT_EQ(page("<script>x = a-- / {{ n }};</script>", data), s("<script>x = a-- /  2 ;</script>"));
    EXPECT_EQ(page("<script>x = a++ / {{ n }};</script>", data), s("<script>x = a++ /  2 ;</script>"));
    // an HTML-like comment is still a comment
    EXPECT_EQ(page("<script>x = 1 <!-- c\n{{ n }}</script>", data), s("<script>x = 1 \n 2 </script>"));
}

TEST(HtmlStencil_Tests, EntitiesAreDecodedAsABrowserDecodesThemInAnAttribute) {
    // the decoder itself (txt-markup 16)
    auto decode = [](const char* text) { return txt::detail::HtmlScanner::decode_entities(text); };
    EXPECT_EQ(decode("&quot;"), "\"");
    EXPECT_EQ(decode("&QUOT;"), "\"");
    EXPECT_EQ(decode("&quot"), "\"");
    EXPECT_EQ(decode("&quot "), "\" ");
    EXPECT_EQ(decode("&quotx"), "&quotx");          // a legacy name before a letter: text
    EXPECT_EQ(decode("&quot="), "&quot=");          // ... and before =
    EXPECT_EQ(decode("&ltx"), "&ltx");
    EXPECT_EQ(decode("&lpar;"), "(");
    EXPECT_EQ(decode("&notin;"), "\xE2\x88\x89");   // the longest name
    EXPECT_EQ(decode("&not "), "\xC2\xAC ");
    EXPECT_EQ(decode("&notit;"), "&notit;");        // &not before a letter, in an attribute
    EXPECT_EQ(decode("&unknown;"), "&unknown;");
    EXPECT_EQ(decode("&#39"), "'");
    EXPECT_EQ(decode("&#x27;"), "'");
    EXPECT_EQ(decode("&#X27"), "'");
    EXPECT_EQ(decode("&#0000000039;"), "'");
    EXPECT_EQ(decode("&#99999999999;"), "\xEF\xBF\xBD");
    EXPECT_EQ(decode("&#0;"), "\xEF\xBF\xBD");
    EXPECT_EQ(decode("&#xD800;"), "\xEF\xBF\xBD");
    EXPECT_EQ(decode("&#128;"), "\xE2\x82\xAC");    // windows-1252
    EXPECT_EQ(decode("&#"), "&#");
    EXPECT_EQ(decode("&#x;"), "&#x;");
    EXPECT_EQ(decode("&amp;amp;"), "&amp;");
    EXPECT_EQ(decode("a&b&&"), "a&b&&");
    EXPECT_EQ(decode(""), "");
    // what the analysis now reads as a browser does
    // &#39 before a space and &QUOT; are quotes: the field is in a string,
    // and its own quote is written as an escape of JavaScript
    EXPECT_EQ(page(R"(<a onclick="x = &#39 + {{ y }} + &#39;">)", txt::object{{"y", "a'b"}}),
              s(R"(<a onclick="x = &#39 + a\u0027b + &#39;">)"));
    EXPECT_EQ(page(R"~(<a onclick="f(&QUOT;{{ x }}&QUOT;)">)~", txt::object{{"x", "a\"b"}}),
              s(R"~(<a onclick="f(&QUOT;a\u0022b&QUOT;)">)~"));
    EXPECT_EQ(page(R"(<a onclick="x = &#0000000039;{{ y }}&#39;">)", txt::object{{"y", "a"}}),
              s(R"(<a onclick="x = &#0000000039;a&#39;">)"));
    // a reference that the next field could finish or change, where the value is more than text
    const char* open = "a character reference at the end of an attribute's text, which what follows could change";
    EXPECT_EQ(refusal(R"~(<a onclick="f(&quot{{ x }}&quot)">)~"), open);
    EXPECT_EQ(refusal(R"(<a href="&{{ x }}">)"), open);                       // x = #106;avascript:...
    EXPECT_EQ(refusal(R"~(<a onclick="f('a&#3{{ x }}')">)~"), open);
    EXPECT_EQ(refusal(R"(<p style="color: &{{ x }}">)"), open);
    // in a query or plain text it changes nothing that matters
    EXPECT_EQ(page(R"(<a href="/s?a=1&{{ k }}=v">)", txt::object{{"k", "b"}}), s(R"(<a href="/s?a=1&b=v">)"));
    EXPECT_EQ(page(R"(<a title="&{{ x }}">)", txt::object{{"x", "amp;"}}), s(R"(<a title="&amp;">)"));
}

TEST(HtmlStencil_Tests, TemplateLiteralsNestedPastTheirCountsAreRefused) {
    // txt-markup 17: the ninth ${ shared the eighth's count, the 256th { wrapped
    auto nested = [](int k) {
        std::string t = "`";
        for (int i = 0; i < k; ++i) {
            t += "${`";
        }
        for (int i = 0; i < k; ++i) {
            t += "`}";
        }
        return "<script>x = " + t + "`;</script>";
    };
    EXPECT_EQ(refusal(nested(8)), "");
    EXPECT_EQ(refusal(nested(9)), "template literals nested more than 8 deep");
    // the braces spaced: {{ would be an action of the template
    auto braces = [](int k) {
        std::string open, close;
        for (int i = 0; i < k; ++i) {
            open += "{ ";
            close += "} ";
        }
        return "<script>x = `${ " + open + close + "}`;</script>";
    };
    EXPECT_EQ(refusal(braces(255)), "");
    EXPECT_EQ(refusal(braces(256)), "more than 255 braces open inside a template literal's ${");
}

TEST(HtmlStencil_Tests, ATrustedUrlInASrcsetHoldsNoComma) {
    // Go's %2c (txt-markup 18): a comma would begin another candidate
    EXPECT_EQ(page(R"(<img srcset="{{ u | safe_url }}">)", txt::object{{"u", "a.png,javascript:x"}}),
              s(R"(<img srcset="a.png%2cjavascript:x">)"));
    EXPECT_EQ(page(R"(<img srcset="{{ u }}">)", txt::object{{"u", "a.png 1x, b.png 2x"}}),
              s(R"(<img srcset="a.png 1x, b.png 2x">)"));
    EXPECT_EQ(page(R"(<img srcset="{{ u }}">)", txt::object{{"u", "a.png 1x, javascript:x 2x"}}),
              s(R"(<img srcset="a.png 1x,#ZgotmplZ">)"));
}

TEST(HtmlStencil_Tests, ReadingIsLinearInTheTemplate) {
    // txt-markup 20: the end tag looked for again at every transition; the
    // reading of a slash over a run of + from its start at every character;
    // a ; looked for to the end at every &
    auto parses = [](const std::string& source) { return txt::html_stencil::parses(string(std::string_view(source))); };
    EXPECT_LINEAR([](size_t n) {
        std::string t = "<script>";
        for (size_t i = 0; i < n; ++i) {
            t += "'a';";
        }
        return t + "</script>";
    }, parses);
    EXPECT_LINEAR([](size_t n) { return "<script>x = a" + std::string(n, '+') + "</script>"; }, parses);
    EXPECT_LINEAR([](size_t n) { return "<a title=\"" + std::string(n, '&') + "\">"; }, parses);
    EXPECT_LINEAR([](size_t n) { return "<a onclick=\"" + std::string(n, '&') + "\">"; }, parses);
    // a long run of + or - keeps its parity in the room the reading keeps
    EXPECT_EQ(page(("<script>x = a" + std::string(1001, '-') + " /{{ v }}/</script>").c_str(),
                   txt::object{{"v", "/"}}),
              string(std::string_view("<script>x = a" + std::string(1001, '-') + " /\\//</script>")));
    EXPECT_EQ(page(("<script>x = a" + std::string(1000, '-') + " / {{ n }}</script>").c_str(),
                   txt::object{{"n", 2}}),
              string(std::string_view("<script>x = a" + std::string(1000, '-') + " /  2 </script>")));
}

TEST(HtmlStencil_Tests, RenderWithinOptions) {
    // txt-markup 21: the limits of stencil_options, as stencil's
    txt::html_stencil t(s("<p>{{ x }}</p>"));
    auto d = txt::object{{"x", "<"}};
    string full = t.render(d);
    EXPECT_EQ(full, s("<p>&lt;</p>"));
    auto fits = t.render(d, txt::stencil_options{.max_output = full.size(), .max_steps = 3});
    ASSERT_TRUE(fits.has_value());
    EXPECT_EQ(*fits, full);
    auto longer = t.render(d, txt::stencil_options{.max_output = full.size() - 1});
    ASSERT_FALSE(longer.has_value());
    EXPECT_EQ(longer.error().message(), s("the page is longer than max_output"));
    auto slower = t.render(d, txt::stencil_options{.max_output = SIZE_MAX, .max_steps = 2});
    ASSERT_FALSE(slower.has_value());
    EXPECT_EQ(slower.error().message(), s("the render took more steps than max_steps"));
    char room[4];
    auto sized = t.render_to(span<char>(room, sizeof room), d, txt::stencil_options{});
    ASSERT_TRUE(sized.has_value());
    EXPECT_EQ(*sized, full.size());
    EXPECT_EQ(std::string(room, sizeof room), "<p>&");
    // a page longer than the first room of a render, within the defaults
    std::string big;
    for (int i = 0; i < 300; ++i) {
        big += "<p title=\"{{ x }}\">{{ x }}</p>";
    }
    txt::html_stencil b{string(std::string_view(big))};
    auto bounded = b.render(d, txt::stencil_options{});
    ASSERT_TRUE(bounded.has_value());
    EXPECT_EQ(*bounded, b.render(d));
    auto cut = b.render(d, txt::stencil_options{.max_output = 2000});
    ASSERT_FALSE(cut.has_value());
}

TEST(HtmlStencil_Tests, AFieldInAnSrcdocIsTextOfItsDocumentEscapedTwice) {
    // the owner's decision on the srcdoc gap (DESIGN 540, P5): not a URL but
    // text of the iframe's document, escaped as HTML text and again as the
    // attribute's value, so markup in the data, escaped or not, stays text
    auto d = txt::object{{"x", "&lt;script&gt;alert(1)&lt;/script&gt;"}, {"b", "<b>"},
                         {"h", "<b>x</b>"}, {"k", "doc"}};
    EXPECT_EQ(page(R"(<iframe srcdoc="<p>{{ x }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<p>&amp;amp;lt;script&amp;amp;gt;alert(1)&amp;amp;lt;/script&amp;amp;gt;</p>"></iframe>)"));
    EXPECT_EQ(page(R"(<iframe srcdoc="{{ b }}"></iframe>)", d), s(R"(<iframe srcdoc="&amp;lt;b&amp;gt;"></iframe>)"));
    EXPECT_EQ(page(R"(<iframe srcdoc={{ b }}></iframe>)", d), s(R"(<iframe srcdoc=&amp;lt;b&amp;gt;></iframe>)"));
    EXPECT_EQ(page(R"(<iframe SRCDOC='{{ b }}'></iframe>)", d), s(R"(<iframe SRCDOC='&amp;lt;b&amp;gt;'></iframe>)"));
    // trusted HTML is the document's markup, escaped once as the value
    EXPECT_EQ(page(R"(<iframe srcdoc="{{ h | safe_html }}"></iframe>)", d),
              s(R"(<iframe srcdoc="&lt;b&gt;x&lt;/b&gt;"></iframe>)"));
    // after a raw-text element of the document has closed, text again
    EXPECT_EQ(page(R"(<iframe srcdoc="<style>p{}</style><p>{{ b }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<style>p{}</style><p>&amp;lt;b&amp;gt;</p>"></iframe>)"));
    // in the document's scripts, styles and tags text escaping is not enough
    const char* inside = "a field in an srcdoc's document outside its text (in a tag, a comment, a script or a "
                         "style, or where the reading cannot follow the document)";
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<script>{{ x }}</script>"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<style>p{color:{{ x }}}</style>"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<a href='{{ x }}'>"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<p title={{ x }}>"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="&lt;script&gt;{{ x }}"></iframe>)"), inside);   // decoded first
    // a name the data could finish into srcdoc, and an & the data could finish into <
    EXPECT_EQ(refusal(R"(<iframe src{{ k }}="<p>">)"),
              "a field inside an attribute's name that something before it began");
    EXPECT_EQ(refusal(R"(<iframe srcdoc="&{{ x }}"></iframe>)"),
              "a character reference at the end of an attribute's text, which what follows could change");
    // from data, srcdoc is no name
    EXPECT_EQ(page(R"(<p {{ n }}="x">)", txt::object{{"n", "srcdoc"}}), s(R"(<p ZgotmplZ="x">)"));
}

//------------------------------------------------------------------------------
// The review of P5 (names, URLs, scripts; the srcdoc document; the limits)
//------------------------------------------------------------------------------
TEST(HtmlStencil_Tests, SpacesBeforeAUrlAreNotItsStart) {
    // the URL parser strips them: javascript: after them is still a scheme
    auto d = txt::object{{"u", "javascript:alert(1)"}, {"p", "javascript:x"}};
    EXPECT_EQ(page(R"(<a href=" {{ u }}">x</a>)", d), s(R"(<a href=" #ZgotmplZ">x</a>)"));
    EXPECT_EQ(page("<a href=\"\n  {{ u }}\">x</a>", d), s("<a href=\"\n  #ZgotmplZ\">x</a>"));
    EXPECT_EQ(page(R"(<a href="&#9;{{ u }}">x</a>)", d), s(R"(<a href="&#9;#ZgotmplZ">x</a>)"));
    EXPECT_EQ(page(R"(<style>p{background:url(" {{ u }}")}</style>)", d),
              s(R"(<style>p{background:url(" #ZgotmplZ")}</style>)"));
    EXPECT_EQ(page(R"(<style>p{background:" {{ u }}"}</style>)", d), s(R"(<style>p{background:" #ZgotmplZ"}</style>)"));
    // a / after the spaces moves the URL on
    EXPECT_EQ(page(R"(<a href=" /{{ p }}">x</a>)", d), s(R"(<a href=" /javascript:x">x</a>)"));
}

TEST(HtmlStencil_Tests, EveryScriptAndHandlerBeginsItsSlashReadingAfresh) {
    // f() before made the next handler's or script's leading / a division
    auto d = txt::object{{"v", "/"}};
    EXPECT_EQ(page(R"~(<a onclick="f()" onmouseover="/{{ v }}/">)~", d),
              s(R"~(<a onclick="f()" onmouseover="/\//">)~"));
    EXPECT_EQ(page("<script>f()</script><script>/{{ v }}/</script>", d),
              s(R"(<script>f()</script><script>/\//</script>)"));
}

TEST(HtmlStencil_Tests, AFieldTheTextFollowsWithAColonIsTheWholeScheme) {
    auto d = txt::object{{"s", "https"}, {"h", "example.com"}};
    EXPECT_EQ(page(R"(<a href="{{ s }}://{{ h }}/">)", d), s(R"(<a href="https://example.com/">)"));
    EXPECT_EQ(page(R"(<a href="{{ s }}://{{ h }}/">)", txt::object{{"s", "MAILTO"}, {"h", "x"}}),
              s(R"(<a href="MAILTO://x/">)"));
    EXPECT_EQ(page(R"(<a href="{{ s }}://{{ h }}/">)", txt::object{{"s", "javascript"}, {"h", "%0aalert(1)//"}}),
              s(R"(<a href="#ZgotmplZ://%0aalert%281%29///">)"));
    EXPECT_EQ(page(R"(<a href="{{ s }}:{{ h }}">)", txt::object{{"s", "data"}, {"h", "text/html,x"}}),
              s(R"(<a href="#ZgotmplZ:text/html,x">)"));
    EXPECT_EQ(page(R"(<style>p{background:url("{{ s }}://{{ h }}")}</style>)",
                   txt::object{{"s", "javascript"}, {"h", "x"}}),
              s(R"(<style>p{background:url("#ZgotmplZ://x")}</style>)"));
    // a trusted URL is the scheme it says
    EXPECT_EQ(page(R"(<a href="{{ s | safe_url }}://x">)", txt::object{{"s", "app"}}), s(R"(<a href="app://x">)"));
    // where the field and the text would make the scheme together: refused
    const char* both = "a colon after a field at a URL's start, which the field and the template's text would make "
                       "a scheme of together";
    EXPECT_EQ(refusal(R"(<a href="{{ s }}x://h">)"), both);
    EXPECT_EQ(refusal(R"(<a href="{{ a }}{{ b }}://h">)"), both);
    EXPECT_EQ(refusal(R"(<a href="{{ s }}{{ if b }}{{ end }}://h">)"), both);
    EXPECT_EQ(refusal(R"(<a href="{{ s }} :x">)"), both);
    // a / ? or # first: the scheme is settled
    EXPECT_EQ(refusal(R"(<a href="{{ u }}/x:y">)"), "");
    EXPECT_EQ(refusal(R"(<a href="https://{{ h }}/">)"), "");
    EXPECT_EQ(refusal(R"(<a href="/{{ a }}:{{ b }}">)"), "");
    // while the scheme may still be the field's, a field after the text is
    // filtered as at the start (java + script:...)
    EXPECT_EQ(page(R"(<a href="{{ a }}p{{ b }}">)", txt::object{{"a", "javascri"}, {"b", "t:alert(1)"}}),
              s(R"(<a href="javascrip#ZgotmplZ">)"));
    EXPECT_EQ(page(R"(<a href="{{ a }}/{{ b }}">)", txt::object{{"a", "x"}, {"b", "t:y"}}), s(R"(<a href="x/t:y">)"));
}

TEST(HtmlStencil_Tests, OnlyDataAndAriaNamesAreFinishedFromData) {
    // after any other prefix ending with -, data could write a name that is
    // no plain text: http-equiv (a refresh, a policy), accept-charset, and
    // the names frameworks read as code (htmx's hx-on, Alpine's x-init,
    // Vue's v-html)
    const char* dash = "a field after an attribute name's prefix ending with - other than data- or aria- (only "
                       "data- and aria- names may be completed from data)";
    EXPECT_EQ(refusal(R"(<meta http-{{ k }}="x">)"), dash);
    EXPECT_EQ(refusal(R"(<meta HTTP-{{ k }}="{{ v }}" content="{{ c }}">)"), dash);
    EXPECT_EQ(refusal(R"(<form accept-{{ k }}="x">)"), dash);
    EXPECT_EQ(refusal(R"(<button hx-{{ k }}="{{ v }}">)"), dash);
    EXPECT_EQ(refusal(R"(<div x-{{ k }}="{{ v }}">)"), dash);
    EXPECT_EQ(refusal(R"(<div v-{{ k }}="{{ v }}">)"), dash);
    // data- and aria- names, in any case, and a trusted name anywhere
    EXPECT_EQ(page(R"(<a data-http-{{ k }}="x">)", txt::object{{"k", "equiv"}}), s(R"(<a data-http-equiv="x">)"));
    EXPECT_EQ(page(R"(<a DATA-{{ k }}="x">)", txt::object{{"k", "id"}}), s(R"(<a DATA-id="x">)"));
    EXPECT_EQ(page(R"(<a aria-{{ k }}="x">)", txt::object{{"k", "label"}}), s(R"(<a aria-label="x">)"));
    EXPECT_EQ(page(R"(<div hx-{{ k | safe_attr }}="x">)", txt::object{{"k", "get"}}), s(R"(<div hx-get="x">)"));
    // a prefix of a special kind keeps its kind, as before
    EXPECT_EQ(page(R"~(<a on-{{ k }}="f({{ v }})">)~", txt::object{{"k", "x"}, {"v", "1"}}),
              s(R"~(<a on-x="f(&#34;1&#34;)">)~"));
}

TEST(HtmlStencil_Tests, ANameThatCouldBecomeSrcsetIsNotFinished) {
    // srcs + et would be a srcset read as one URL, its candidates unfiltered
    EXPECT_EQ(refusal(R"(<img srcs{{ k }}="{{ a }}">)"),
              "a field inside an attribute's name that something before it began");
    EXPECT_EQ(refusal(R"(<img SRCSE{{ k }}="{{ a }}">)"),
              "a field inside an attribute's name that something before it began");
    EXPECT_EQ(refusal(R"(<img srcs{{/* c */}}et="{{ a }}">)"),
              "the template's text continues an attribute's name that something before it began");
    EXPECT_EQ(refusal(R"(<img data-srcs{{ k }}="{{ a }}">)"),
              "a field inside an attribute's name that something before it began");
    // a whole srcset continued keeps its kind (only stricter escaping is reached)
    EXPECT_EQ(refusal(R"(<img srcset{{ k }}="{{ a }}">)"), "");
}

TEST(HtmlStencil_Tests, TheSrcdocDocumentIsReadAsABrowserReadsIt) {
    const char* inside = "a field in an srcdoc's document outside its text (in a tag, a comment, a script or a "
                         "style, or where the reading cannot follow the document)";
    auto d = txt::object{{"b", "<b>"}};
    // an end tag is one only before a space, / or >
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<script></script1>{{ x }}"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<script></script->{{ x }}"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<style></style.>{{ x }}"></iframe>)"), inside);
    EXPECT_EQ(refusal("<iframe srcdoc=\"<script></script\v>{{ x }}\"></iframe>"), inside);
    EXPECT_EQ(page(R"(<iframe srcdoc="<script></script >{{ b }}"></iframe>)", d),
              s(R"(<iframe srcdoc="<script></script >&amp;lt;b&amp;gt;"></iframe>)"));
    // a script's <!-- (its escaped text, where </script> may not end it)
    EXPECT_EQ(refusal("<iframe srcdoc=\"<script><!--\ndocument.write('<script></script>');\n{{ x }}\n//--></script>\">"
                      "</iframe>"),
              inside);
    // comments end at --> (and --!>, <!-->, <!--->), quotes nothing in them
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<!-- " --><script>/* " -->*/{{ x }}</script>'></iframe>)"), inside);
    EXPECT_EQ(page(R"(<iframe srcdoc="<!-- don't --><p>{{ b }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<!-- don't --><p>&amp;lt;b&amp;gt;</p>"></iframe>)"));
    EXPECT_EQ(page(R"(<iframe srcdoc="<!-- a --!><!--><!---><p>{{ b }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<!-- a --!><!--><!---><p>&amp;lt;b&amp;gt;</p>"></iframe>)"));
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<!-- {{ x }} -->"></iframe>)"), inside);   // x = -- would end it
    // a bogus comment, a DOCTYPE, <? end at the first >, quotes nothing in them
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<!DOCTYPE a "x><script>" >{{ x }}'></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<?p "?><script>"?>{{ x }}'></iframe>)"), inside);
    EXPECT_EQ(page(R"(<iframe srcdoc="<!DOCTYPE html><p>{{ b }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<!DOCTYPE html><p>&amp;lt;b&amp;gt;</p>"></iframe>)"));
    // RCDATA: no tags and no quotes to its end tag; a field in it is text
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<textarea><a b="</textarea><script>/*">*/{{ x }}</script>'></iframe>)"),
              inside);
    EXPECT_EQ(page(R"(<iframe srcdoc="<textarea>{{ b }}</textarea>"></iframe>)", d),
              s(R"(<iframe srcdoc="<textarea>&amp;lt;b&amp;gt;</textarea>"></iframe>)"));
    EXPECT_EQ(page(R"(<iframe srcdoc="<title>{{ b }}</title><p>{{ b }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<title>&amp;lt;b&amp;gt;</title><p>&amp;lt;b&amp;gt;</p>"></iframe>)"));
    // foreign content and noscript: not followed, every later field refused
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<svg><script><![CDATA[/*</script>*/]]>{{ x }}</script></svg>'></iframe>)"),
              inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<math></math><p>{{ x }}</p>"></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<noscript><style></noscript>{{ x }}"></iframe>)"), inside);
    // a quote opens a value only where a value begins; = before a name begins it
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<p b=y"z><script>">{{ x }}</script>'></iframe>)"), inside);
    EXPECT_EQ(refusal(R"(<iframe srcdoc='<p ="><script>">{{ x }}</script>'></iframe>)"), inside);
    EXPECT_EQ(page(R"(<iframe srcdoc="<p b=y'z>{{ b }}</p>"></iframe>)", d),
              s(R"(<iframe srcdoc="<p b=y'z>&amp;lt;b&amp;gt;</p>"></iframe>)"));
    // an end tag the run's end cuts is not followed
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<script></scr{{/* c */}}ipt><style></script>{{ x }}"></iframe>)"), inside);
    // an open reference matters anywhere in it: what the data finishes is a
    // character of the document, which with the text before it can be markup
    const char* open = "a character reference at the end of an attribute's text, which what follows could change";
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<p>R&D{{ b }}</p>"></iframe>)"), open);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="&lt;title&gt;&lt;/title&Ta{{ x }}&lt;script&gt;">)"), open);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<p>&l{{ x }}</p>"></iframe>)"), open);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<p>&#{{ x }}</p>"></iframe>)"), open);
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<p>&{{/* c */}}lt;script>"></iframe>)"), open);
    // and in a URL only before its scheme is settled
    EXPECT_EQ(page(R"(<a href="/a/b&c{{ x }}">)", txt::object{{"x", "d"}}), s(R"(<a href="/a/b&cd">)"));
    EXPECT_EQ(refusal(R"(<a href="a&{{ x }}">)"), open);
}

TEST(HtmlStencil_Tests, AScriptsTypeIsItsFirstDecoded) {
    auto d = txt::object{{"x", "1;alert(2)"}, {"y", "<b>"}};
    // decoded: text/j&#97;vascript is JavaScript
    EXPECT_EQ(page(R"(<script type="text/j&#97;vascript">var a = {{ x }};</script>)", d),
              s(R"~(<script type="text/j&#97;vascript">var a = "1;alert(2)";</script>)~"));
    // the first of two, as the browser reads them
    EXPECT_EQ(page(R"(<script type="module" type="text/plain">{{ x }}</script>)", d),
              s(R"~(<script type="module" type="text/plain">"1;alert(2)"</script>)~"));
    EXPECT_EQ(page(R"(<script type="text/plain" type="module">{{ y }}</script>)", d),
              s(R"(<script type="text/plain" type="module">&lt;b&gt;</script>)"));
    EXPECT_EQ(page(R"(<script type type="text/plain">{{ x }}</script>)", d),
              s(R"~(<script type type="text/plain">"1;alert(2)"</script>)~"));
    // a first type a block splits is read as JavaScript, the second not at all
    EXPECT_EQ(page(R"(<script type="mod{{/* c */}}ule" type="text/plain">{{ x }}</script>)", d),
              s(R"~(<script type="module" type="text/plain">"1;alert(2)"</script>)~"));
}

TEST(HtmlStencil_Tests, AScriptsTokenAnActionSplitsIsReadWhole) {
    auto d = txt::object{{"n", 2}, {"v", "/"}, {"b", true}};
    // a -- across an action is a division
    EXPECT_EQ(page("<script>x = a -{{/* c */}}- /{{ n }}/i;</script>", d), s("<script>x = a -- / 2 /i;</script>"));
    // a keyword across one begins a pattern
    EXPECT_EQ(page("<script>function f(){ ret{{/* c */}}urn /{{ v }}/; }</script>", d),
              s(R"(<script>function f(){ return /\//; }</script>)"));
    // branches that end in different tokens, which the text after them continues
    EXPECT_EQ(refusal("<script>x = {{ if b }}a{{ else }}b{{ end }}c;</script>"),
              "a JavaScript token that branches of the template end differently and the text after them continues");
    EXPECT_EQ(page("<script>x = v{{ if b }}1{{ end }} / 2;</script>", d), s("<script>x = v1 / 2;</script>"));
}

TEST(HtmlStencil_Tests, AnHtmlCloseCommentIsOneOnlyAtALinesStart) {
    auto d = txt::object{{"n", 2}};
    // i-->0 is i-- > 0 (Go took the rest of the line for a comment)
    EXPECT_EQ(page("<script>while (i-->0) x = {{ n }};</script>", d), s("<script>while (i-->0) x =  2 ;</script>"));
    // after nothing but spaces and comments on its line: a comment
    EXPECT_EQ(page("<script>x = 1\n  --> c {{ n }}\nf()</script>", d), s("<script>x = 1\n  \nf()</script>"));
    EXPECT_EQ(page("<script>x = 1\n/* c */ --> c {{ n }}\nf()</script>", d), s("<script>x = 1\n  \nf()</script>"));
}

TEST(HtmlStencil_Tests, RenderToWithinOptionsAtItsBoundaries) {
    txt::html_stencil t(s("<p>{{ x }}</p>"));
    auto d = txt::object{{"x", "<"}};
    // past max_output: an error, the page to the step that passed it in the buffer as far as it holds
    char room[4];
    auto cut = t.render_to(span<char>(room, sizeof room), d, txt::stencil_options{.max_output = 5});
    ASSERT_FALSE(cut.has_value());
    EXPECT_EQ(cut.error().message(), s("the page is longer than max_output"));
    EXPECT_EQ(std::string(room, sizeof room), "<p>&");
    // no steps at all
    auto none = t.render_to(span<char>(room, sizeof room), d, txt::stencil_options{.max_steps = 0});
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().message(), s("the render took more steps than max_steps"));
    // exactly the page, into no room: its size
    auto sized = t.render_to(span<char>(), d, txt::stencil_options{.max_output = 11});
    ASSERT_TRUE(sized.has_value());
    EXPECT_EQ(*sized, 11u);
    // the default template within no room and no steps
    txt::html_stencil empty;
    auto nothing = empty.render(d, txt::stencil_options{.max_output = 0, .max_steps = 0});
    ASSERT_TRUE(nothing.has_value());
    EXPECT_EQ(*nothing, s(""));
}

TEST(HtmlStencil_Tests, TheSecondReviewOfTheFixUps) {
    auto d = txt::object{{"v", "alert(1)"}, {"x", "alert(1)"}, {"h", 12}, {"m", 30}, {"n", 2},
                         {"items", txt::list{1, 2}}, {"src", "/a.js"}, {"u", "a\"b"}};
    // any space of JavaScript before --> leaves it a comment (\v here)
    EXPECT_EQ(page("<script>\n\v-->`\n{{ v }}\n\v-->`\n</script>", d),
              s("<script>\n\v\n\"alert(1)\"\n\v\n</script>"));
    // a select ignores a title in it, and not a script, in older parsers
    EXPECT_EQ(refusal(R"(<iframe srcdoc="<select><title><script>{{ x }}</script></title></select>"></iframe>)"),
              "a field in an srcdoc's document outside its text (in a tag, a comment, a script or a style, or "
              "where the reading cannot follow the document)");
    // a CSS string is no URL's scheme: a time stays a time, as in Go
    EXPECT_EQ(page(R"(<style>p{content:"{{ h }}:{{ m }}"}</style>)", d), s(R"(<style>p{content:"12:30"}</style>)"));
    EXPECT_EQ(refusal(R"(<style>p{content:"{{ n }} items: done"}</style>)"), "");
    // a type in a branch: the tag still parses
    EXPECT_EQ(page(R"(<script {{ if b }}type="module"{{ end }} src="{{ src }}"></script>)",
                   txt::object{{"b", true}, {"src", "/a.js"}}),
              s(R"(<script type="module" src="/a.js"></script>)"));
    // a range after a word, its body beginning with a space
    EXPECT_EQ(page("<script>var total = 0{{ range items }} + {{ . }}{{ end }};</script>", d),
              s("<script>var total = 0 +  1  +  2 ;</script>"));
    // a word longer than ten that an action splits stays a word, never a keyword
    EXPECT_EQ(page("<script>x = lengthOfItems{{/* c */}}return /{{ n }}/2;</script>", d),
              s("<script>x = lengthOfItemsreturn / 2 /2;</script>"));
    // a comment's opening or end, or an escape, that an action splits
    const char* split = "a comment, a tag or a substitution of a script or a style that an action of the template "
                        "splits";
    EXPECT_EQ(refusal("<script>x = a /{{/* c */}}* b */ {{ v }}</script>"), split);
    EXPECT_EQ(refusal("<script>x = 1 <!{{/* c */}}-- {{ v }}\n</script>"), split);
    EXPECT_EQ(refusal("<script>x = 1 <!{{/* a */}}-{{/* b */}}- {{ v }}\n</script>"), split);
    EXPECT_EQ(refusal(R"(<a onclick="/* a *{{/* c */}}/ '{{ v }}'">)"), split);
    EXPECT_EQ(refusal(R"(<style>p{color:red}/{{/* c */}}* x */</style>)"), split);
    EXPECT_EQ(refusal(R"(<script>x = 'a\{{/* c */}}'; y = '{{ v }}'</script>)"),
              "a backslash at the end of a string's text, which what follows it (a field, or text after an action) "
              "would escape");
    EXPECT_EQ(refusal(R"(<script>x = 'a\\{{/* c */}}'; y = '{{ v }}'</script>)"), "");
    // the spaces of JavaScript beyond ASCII: no token, before --> or a slash
    EXPECT_EQ(page("<script>x = 1\n\xC2\xA0--> c {{ n }}\nf()</script>", d),
              s("<script>x = 1\n\xC2\xA0\nf()</script>"));
    EXPECT_EQ(page("<script>return\xC2\xA0/{{ v }}/</script>", txt::object{{"v", "/"}}),
              s("<script>return\xC2\xA0/\\//</script>"));
    EXPECT_EQ(page("<script>x = 1\n\xC3\xA9-->0 + {{ n }}\n</script>", d),
              s("<script>x = 1\n\xC3\xA9-->0 +  2 \n</script>"));
    // an import map is JSON the browser acts on: a value written as JSON
    EXPECT_EQ(page(R"(<script type="importmap">{"imports": {"a": {{ u }} } }</script>)", d),
              s(R"(<script type="importmap">{"imports": {"a": "a\"b" } }</script>)"));
}

TEST(HtmlStencil_Tests, AnEscapeOrAnOpeningThatAnActionLeavesOpenIsRefused) {
    // the third review of P5: a string's text that ends in a backslash is
    // refused before a field and a block too, as Go refuses it, the text
    // read as the browser decodes it in a value; a \ before a field made the
    // field's own escape of a quote end the string (x = \ wrote "a\\\")
    const char* open = "a backslash at the end of a string's text, which what follows it (a field, or text after an "
                       "action) would escape";
    EXPECT_EQ(refusal(R"(<script>var s = "a\{{ x }}"; f({{ y }})</script>)"), open);
    EXPECT_EQ(refusal(R"(<script>var s = 'a\{{ if b }}c{{ end }}'</script>)"), open);
    EXPECT_EQ(refusal(R"(<script>var r = /a\{{ x }}/</script>)"), open);
    EXPECT_EQ(refusal(R"(<a onclick="s = 'a&#92;{{ x }}'">)"), open);
    EXPECT_EQ(refusal(R"(<style>p{content:"a\{{ x }}"}</style>)"), open);
    EXPECT_EQ(refusal(R"(<style>p{background:url(a\{{ x }})}</style>)"), open);
    EXPECT_EQ(refusal(R"(<script>var s = "a\\{{ x }}"</script>)"), "");
    // a value's quote ends what its handler left open
    EXPECT_EQ(refusal(R"(<a onclick="s = 'a\" title="{{ x }}">)"), "");
    // an escaped ) or quote of a url() is the URL's text, not its end
    EXPECT_EQ(page(R"(<style>p{background:url(a\){{ x }})}</style>)", txt::object{{"x", "b c"}}),
              s(R"(<style>p{background:url(a\)b%20c)}</style>)"));
    // a \< before a script's end tag in a string is written \x3C, as a < is
    EXPECT_EQ(page(R"(<script>var s = "\</script>{{ x }}";</script>)", txt::object{{"x", "a b"}}),
              s(R"(<script>var s = "\x3C/script>a b";</script>)"));
    // a comment's opening that blocks part: the text a block may lead to is read
    const char* split = "a comment, a tag or a substitution of a script or a style that an action of the template "
                        "splits";
    EXPECT_EQ(refusal("<script>x = a /{{ if b }}* c /{{ end }} {{ v }};</script>"), split);
    EXPECT_EQ(refusal("<script>{{ range xs }}* 2 /{{ end }}</script>"), split);
    EXPECT_EQ(refusal("<script>x = 1 <!{{ if b }}--{{ end }} {{ v }}\n</script>"), split);
    // in a value, as the browser decodes it: &#42; is a *
    EXPECT_EQ(refusal(R"(<a onclick="a/{{/* c */}}&#42; b */ {{ v }}">)"), split);
    // a field that may write nothing: a comment's end, a CSS comment's opening
    EXPECT_EQ(refusal("<script>/* a *{{ x }}/ b */ f({{ y }})</script>"), split);
    EXPECT_EQ(refusal("<style>p{width:calc(1px/{{ x }}*2)}</style>"), split);
    // a script's or a style's end tag that an action splits, or a field finishes
    // in a script's string a < the run's end cuts that could begin one is written \x3C
    EXPECT_EQ(page(R"(<script>var s = "</scr{{/* c */}}ipt><p title={{ x }}>";</script>)", txt::object{{"x", "a"}}),
              s(R"(<script>var s = "\x3C/script><p title=a>";</script>)"));
    EXPECT_EQ(page(R"(<script>var s = "</scr{{ x }}";</script>)", txt::object{{"x", "a"}}),
              s(R"(<script>var s = "\x3C/scra";</script>)"));
    EXPECT_EQ(refusal(R"(<script>x = 1;</scr{{ if b }}ipt>{{ end }}</script>)"), split);
    EXPECT_EQ(refusal(R"(<style>p{content:"</sty{{/* c */}}le>"}</style>)"), split);
    // a field after a string's < could write !-- (a <!-- the browser reads): the < is written \x3C
    EXPECT_EQ(page(R"(<script>var s = "1 <{{ x }}";</script>)", txt::object{{"x", "!--"}}),
              s(R"(<script>var s = "1 \x3C!--";</script>)"));
    // what stays allowed: a field in a script's code after a / or a <, a CSS
    // value after a / and text that opens nothing, a < and a space before a
    // field in a string
    auto d = txt::object{{"n", 2}, {"x", "a"}, {"b", true}};
    EXPECT_EQ(page("<script>x = a /{{ n }}* 3; y = i <{{ n }};</script>", d),
              s("<script>x = a / 2 * 3; y = i < 2 ;</script>"));
    EXPECT_EQ(page("<style>p{font:12px/{{ n }} serif}</style>", d), s("<style>p{font:12px/2 serif}</style>"));
    EXPECT_EQ(page(R"(<script>var s = "1 < {{ x }}";</script>)", d), s(R"(<script>var s = "1 < a";</script>)"));
    EXPECT_EQ(page("<script>x = a -{{ if b }}1{{ end }};</script>", d), s("<script>x = a -1;</script>"));
    // a CSS value beginning with * would open a comment after the template's /
    EXPECT_EQ(page("<style>p{width:calc(1px/{{ x }})}</style>", txt::object{{"x", "*"}}),
              s("<style>p{width:calc(1px/ZgotmplZ)}</style>"));
}

TEST(HtmlStencil_Tests, ATagsNameIsNotContinuedAfterARun) {
    // <scr + ipt> is a <script> to the browser, its content text to a
    // reading of the two runs apart (Go writes it from the data): a field
    // after a tag's name finishes it with digits only (DESIGN 543)
    EXPECT_EQ(page("<scr{{ x }}>{{ y }}", txt::object{{"x", "ipt"}, {"y", "<b>"}}), s("<scrZgotmplZ>&lt;b&gt;"));
    EXPECT_EQ(page("<STY{{ x }}>", txt::object{{"x", "le"}}), s("<STYZgotmplZ>"));
    EXPECT_EQ(page("<scr{{ x }}>", txt::object{{"x", 1}}), s("<scr1>"));
    EXPECT_EQ(refusal("<scr{{/* c */}}ipt>{{ y }}</script>"),
              "the template's text continues a tag's name that something before it began");
    EXPECT_EQ(refusal("<s{{ if b }}tyle{{ end }}>{{ y }}</style>"),
              "the template's text continues a tag's name that something before it began");
    // what ends the name may follow, in a branch or not; a trusted attribute
    auto d = txt::object{{"b", true}, {"a", " class=x"}, {"n", "title"}, {"level", 2}};
    EXPECT_EQ(page(R"(<s{{ if b }} class="x"{{ end }}>)", d), s(R"(<s class="x">)"));
    EXPECT_EQ(page("<s{{ if b }}{{ end }}>", d), s("<s>"));
    EXPECT_EQ(page("<scr{{/* c */}}/>", d), s("<scr/>"));
    EXPECT_EQ(page("<sty{{ a | safe_attr }}>", d), s("<sty class=x>"));
    EXPECT_EQ(page("<p {{ n }}>", d), s("<p title>"));
    // any other name: digits from data go on with it, letters never (<b + ase would be a base)
    EXPECT_EQ(page("<h{{ level }}>x</h{{ level }}>", d), s("<h2>x</h2>"));
    EXPECT_EQ(page("<h{{/* c */}}1>", d), s("<h1>"));
    EXPECT_EQ(page(R"(<b{{ x }} href="{{ u }}">)", txt::object{{"x", "ase"}, {"u", "/a"}}),
              s(R"(<bZgotmplZ href="/a">)"));
    EXPECT_EQ(page("<i{{ x }}>", txt::object{{"x", "frame"}}), s("<iZgotmplZ>"));
    // a name that is or could become title or textarea, or is script or style: what follows unmakes or makes it
    EXPECT_EQ(refusal("<script{{ n }}>{{ n }}</script>"), "a field inside a tag's name");
    EXPECT_EQ(refusal("<title{{ n }}>{{ n }}</title>"), "a field inside a tag's name");
    EXPECT_EQ(page("<t{{ n }}>{{ n }}", d), s("<tZgotmplZ>title"));
    EXPECT_EQ(refusal("<script{{/* c */}}x>"),
              "the template's text continues a tag's name that something before it began");
}

TEST(HtmlStencil_Tests, TheReviewOfTheThirdFixUps) {
    const char* split = "a comment, a tag or a substitution of a script or a style that an action of the template "
                        "splits";
    auto d = txt::object{{"n", 2}, {"x", "a"}, {"v", "${alert(1)}"}};
    // a template literal's ${ an action splits: the expression the browser runs
    EXPECT_EQ(refusal("<script>let s = `${{ a }}{ {{ b }} }`;</script>"), split);
    EXPECT_EQ(page("<script>let s = `Total: ${{ n }}`;</script>", d), s("<script>let s = `Total: $2`;</script>"));
    // a --> at a run's start in a handler: its line is not seen (i-- > here)
    EXPECT_EQ(refusal("<button onclick=\"i=1;i{{/* c */}}-->`\n{{ v }}\n`\">"),
              "an HTML-like comment (-->) at the start of a run of a handler's text, whose line the text before the "
              "action may have begun");
    EXPECT_EQ(refusal("<a onclick=\"f()\n--> c {{ x }}\">"), "");
    // a character of a script's text an action splits (a no-break space)
    EXPECT_EQ(refusal("<script>x = 1\n\xC2{{/* c */}}\xA0--> {{ n }}\n</script>"),
              "a character of a script's text that an action splits");
    // <!-- and <script in a script's string: written \x3C, as Go writes them
    EXPECT_EQ(page(R"(<script>var s = "<!--<script>"; {{ x }}</script>)", d),
              s(R"(<script>var s = "\x3C!--\x3Cscript>"; "a"</script>)"));
    EXPECT_EQ(page(R"(<script>var s = '\<script>'; {{ x }}</script>)", d),
              s(R"(<script>var s = '\x3Cscript>'; "a"</script>)"));
    EXPECT_EQ(page(R"(<script>var s = "<scripts"; {{ x }}</script>)", d),
              s(R"(<script>var s = "\x3Cscripts"; "a"</script>)"));
    // and split by an action, or begun before a field: the < the run's end cuts is written \x3C
    EXPECT_EQ(page(R"(<script>var s = "<!-{{/* c */}}-<scr{{/* c */}}ipt>"; {{ x }}</script>)", d),
              s(R"(<script>var s = "\x3C!--\x3Cscript>"; "a"</script>)"));
    EXPECT_EQ(page(R"(<script>var s = "<scr{{ x }}";</script>)", d), s(R"(<script>var s = "\x3Cscra";</script>)"));
    // a CSS url( an action splits, or a field's letters finish: its content would be read as a value
    EXPECT_EQ(refusal("<style>p{background:url{{/* c */}}({{ x }})}</style>"), split);
    EXPECT_EQ(refusal("<style>p{background:u{{ x }}(a)}</style>"), split);
    EXPECT_EQ(page("<style>p{background:{{ x }}(a)}</style>", txt::object{{"x", "url"}}),
              s("<style>p{background:ZgotmplZ(a)}</style>"));
    EXPECT_EQ(page("<style>p{transform:{{ x }}(10deg)}</style>", txt::object{{"x", "rotate"}}),
              s("<style>p{transform:rotate(10deg)}</style>"));
    EXPECT_EQ(page("<style>p{background:url({{ x }})}</style>", d), s("<style>p{background:url(a)}</style>"));
    // a line comment of JavaScript ends at U+2028 too: the template literal after it is read
    EXPECT_EQ(page(R"(<a onclick="// c&#x2028;`&#10;{{ v }}&#10;`;&#10;//`">)", d),
              s(R"(<a onclick="// c&#x2028;`&#10;\u0024\u007balert(1)\u007d&#10;`;&#10;//`">)"));
}

TEST(HtmlStencil_Tests, TheCompletePackagesFirstReview) {
    // an end tag whose name the run's end cuts: what follows could go on with it
    const char* cut = "an end tag whose name the run's end cuts (what follows could go on with the name)";
    EXPECT_EQ(refusal("<script>var a = 1</script{{ x }}>/ + {{ y }};</script>"), cut);
    EXPECT_EQ(refusal("<style>p{}</style{{ x }}>"), cut);
    EXPECT_EQ(refusal("<textarea>a</textarea{{ x }}>"), cut);
    // a style's ( after a field that another field or a block parts from it
    const char* paren = "a ( of a style after a field that another field or a block parts from it, which with the "
                        "field could make url(";
    EXPECT_EQ(refusal("<style>p{background:{{ a }}{{ b }}(x)}</style>"), paren);
    EXPECT_EQ(refusal("<style>p{background:{{ a }}{{ if c }}{{ end }}(x)}</style>"), paren);
    // url( only where an identifier begins: #menu{{ x }} and blur( stay natural
    EXPECT_EQ(page("<style>#menu{{ x }}{color:red}</style>", txt::object{{"x", "1"}}),
              s("<style>#menu1{color:red}</style>"));
    EXPECT_EQ(page("<style>p{filter:{{ f }}(2px)}</style>", txt::object{{"f", "blur"}}),
              s("<style>p{filter:blur(2px)}</style>"));
    EXPECT_EQ(page("<style>p{background:{{ f }}(x)}</style>", txt::object{{"f", "URL"}}),
              s("<style>p{background:ZgotmplZ(x)}</style>"));
    // Go's nudge: a branch ending in a tag meets one ending in a name
    EXPECT_EQ(page(R"(<option value="{{ v }}"{{ if s }} selected{{ end }}>)", txt::object{{"v", "1"}, {"s", true}}),
              s(R"(<option value="1" selected>)"));
    EXPECT_EQ(page("<input {{ if c }}checked{{ end }}>", txt::object{{"c", false}}), s("<input >"));
    EXPECT_EQ(refusal("<input {{ if c }}checked{{ end }}{{ n }}>"),
              "a field inside an attribute's name that something before it began");
    // a tag's name as the browser reads it, to a space, / or >: <script.x> is no script
    EXPECT_EQ(page("<script.x>{{ x }}</script>", txt::object{{"x", "<b>"}}), s("<script.x>&lt;b&gt;</script>"));
    // tag names Go finds ambiguous and refuses, read as the browser reads them: the fields stay text
    EXPECT_EQ(page("<title=>{{ x }}", txt::object{{"x", "<b>"}}), s("<title=>&lt;b&gt;"));
    EXPECT_EQ(page("<onclick=</p>{{ x }}<a=-->", txt::object{{"x", "<b>"}}), s("<onclick=</p>&lt;b&gt;<a=-->"));
}

TEST(HtmlStencil_Tests, TheCompletePackagesFinalReview) {
    // trusted HTML in an srcdoc's title or textarea is text too: its
    // </title> would end the element in the iframe's document
    auto h = txt::object{{"h", "</title><b>"}, {"t", "</textarea><b>"}};
    EXPECT_EQ(page(R"(<iframe srcdoc="<title>{{ h | safe_html }}</title>"></iframe>)", h),
              s(R"(<iframe srcdoc="<title>&amp;lt;/title&amp;gt;&amp;lt;b&amp;gt;</title>"></iframe>)"));
    EXPECT_EQ(page(R"(<iframe srcdoc="<textarea>{{ t | safe_html }}</textarea>"></iframe>)", h),
              s(R"(<iframe srcdoc="<textarea>&amp;lt;/textarea&amp;gt;&amp;lt;b&amp;gt;</textarea>"></iframe>)"));
    // a slash after yield or await: a pattern in a generator or an async
    // function, a division where they are names
    const char* slash = "a slash that could start a division or a regular expression";
    EXPECT_EQ(refusal("<script>function* g(){ yield /{{ v }}/; }</script>"), slash);
    EXPECT_EQ(refusal("<script>async function f(){ await /{{ v }}/; }</script>"), slash);
    EXPECT_EQ(page("<script>function* g(){ yield {{ v }}; }</script>", txt::object{{"v", 1}}),
              s("<script>function* g(){ yield  1 ; }</script>"));
    // a field longer than what is left of max_output stops making its text:
    // a nested width over a long list asked for ~65 MB of < at once
    vector<txt::value> many;
    for (int i = 0; i < 1000; ++i) {
        many.push_back(txt::value("<"));
    }
    txt::html_stencil wide(s("<p>{{ xs::>65535 }}</p>"));
    auto data = txt::object{{"xs", txt::list(many)}};
    auto r = wide.render(data, txt::stencil_options{});
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().message(), s("the page is longer than max_output"));
    char room[16];
    auto lent = wide.render_to(span<char>(room, sizeof room), data, txt::stencil_options{});
    ASSERT_FALSE(lent.has_value());
    // a value of shared parts in a script: its JSON stops past the room
    txt::value x = txt::list{"aaaa"};
    for (int i = 0; i < 40; ++i) {
        x = txt::list{x, x};
    }
    txt::html_stencil json(s("<script>var d = {{ d }};</script>"));
    auto j = json.render(txt::object{{"d", x}}, txt::stencil_options{.max_output = 1 << 16});
    ASSERT_FALSE(j.has_value());
    EXPECT_EQ(j.error().message(), s("the page is longer than max_output"));
    // a value whose text is longer than the room but whose escaping drops
    // it (a name from data refused): the page within the limits is the
    // plain render's (the fuzzer's crash: the text was measured, not what
    // is written)
    txt::html_stencil name(s("<a {{ x }}>"));
    auto longer = txt::object{{"x", string(std::string_view(std::string(100, '-')))}};
    string plain = name.render(longer);
    ASSERT_EQ(plain, s("<a ZgotmplZ>"));
    auto exact = name.render(longer, txt::stencil_options{.max_output = plain.size()});
    ASSERT_TRUE(exact.has_value());
    EXPECT_EQ(*exact, plain);
    EXPECT_FALSE(name.render(longer, txt::stencil_options{.max_output = plain.size() - 1}).has_value());
    // within the room the bounded page is the plain one
    vector<txt::value> two;
    two.push_back(txt::value("<"));
    two.push_back(txt::value("b"));
    txt::html_stencil narrow(s("<p>{{ xs::>3 }}</p>"));
    auto small = txt::object{{"xs", txt::list(two)}};
    auto fits = narrow.render(small, txt::stencil_options{});
    ASSERT_TRUE(fits.has_value());
    EXPECT_EQ(*fits, narrow.render(small));
}
