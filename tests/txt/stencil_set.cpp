//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Templates that call one another (DESIGN 614): define, template and block
// in one source (stencil, html_stencil) and in sets of files (stencil_set,
// html_stencil_set), and html_stencil's nonce.
//
// The single-source syntax is asked of Go's text/template by
// tools/stencil_oracle.go (tests/txt/stencil_tests.h, run by stencil.cpp);
// the sets are asked of text/template and html/template by
// tools/stencil_set_oracle.go (tests/txt/stencil_set_tests.h), whose
// comment says how the scoping of a set is made Go's answer. What neither
// oracle asks — errors, limits, the order of the lookup, the contexts of
// html calls, the nonce — is derived here by hand from DESIGN 614 and the
// HTML standard, each expected value with its reason.
#include <tests/types.h>
#include <tests/txt/stencil_set_tests.h>

#include <sgcl/txt/stencil_set.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>

#include <string>
#include <string_view>

namespace {
    // The data tools/stencil_set_oracle.go builds, field for field
    txt::value set_data() {
        return txt::object{
            {"name", "ada lovelace"},
            {"n", 42},
            {"html", "<b>\"x\" & 'y'</b>"},
            {"tags", txt::list{"one", "two"}},
            {"user", txt::object{{"first", "ada"}, {"last", "lovelace"}}},
            {"rows", txt::list{
                txt::object{{"who", "ada"}, {"on", true}},
                txt::object{{"who", "bob"}, {"on", false}},
            }},
        };
    }

    txt::stencil_files files_of(std::string_view joined) {
        txt::stencil_files files;
        size_t at = 0;
        while (at <= joined.size()) {
            size_t end = joined.find('\x1e', at);
            if (end == std::string_view::npos) {
                end = joined.size();
            }
            std::string_view one = joined.substr(at, end - at);
            size_t sep = one.find('\x1f');
            files.insert_or_assign(string(one.substr(0, sep)), string(one.substr(sep + 1)));
            at = end + 1;
        }
        return files;
    }

    txt::stencil_files files(std::initializer_list<std::pair<const char*, const char*>> list) {
        txt::stencil_files out;
        for (auto& [name, source] : list) {
            out.insert_or_assign(string(name), string(source));
        }
        return out;
    }

    string render_one(const char* source, const txt::value& data = txt::value()) {
        auto t = txt::stencil::parse(string(source));
        EXPECT_TRUE(t.has_value()) << source << ": " << (t ? "" : t.error().message().c_str());
        return t ? t->render(data) : string();
    }

    string refusal(const char* source) {
        auto t = txt::stencil::parse(string(source));
        EXPECT_FALSE(t.has_value()) << source;
        return t ? string() : t.error().message();
    }

    string html_refusal(const char* source) {
        auto t = txt::html_stencil::parse(string(source));
        EXPECT_FALSE(t.has_value()) << source;
        return t ? string() : t.error().message();
    }

    // a tree of the given depth: {name, kids: [tree of depth - 1]}
    txt::value chain(size_t depth) {
        txt::value v = txt::object{{"name", "leaf"}, {"kids", txt::list{}}};
        for (size_t k = 0; k < depth; ++k) {
            v = txt::object{{"name", "n"}, {"kids", txt::list{v}}};
        }
        return v;
    }

    struct article {
        string title;
        int64_t views = 0;
        vector<string> tags;

        void describe(field_list& f) {
            f.add("title", title);
            f.add("views", views);
            f.add("tags", tags);
        }
    };
}

//------------------------------------------------------------------------
// The sets Go's text/template and html/template render alike
//------------------------------------------------------------------------
TEST(StencilSet, GoOracle) {
    for (const auto& c : oracle::GoSetTests) {
        auto fs = files_of(c.files);
        if (c.html) {
            auto set = txt::html_stencil_set::parse(fs);
            ASSERT_TRUE(set.has_value()) << c.entry << ": " << set.error().file() << " " << set.error().message();
            auto page = set->render(string(c.entry), set_data());
            ASSERT_TRUE(page.has_value()) << c.entry << ": " << page.error().message();
            EXPECT_EQ(*page, c.want) << c.entry;
        } else {
            auto set = txt::stencil_set::parse(fs);
            ASSERT_TRUE(set.has_value()) << c.entry << ": " << set.error().file() << " " << set.error().message();
            auto page = set->render(string(c.entry), set_data());
            ASSERT_TRUE(page.has_value()) << c.entry << ": " << page.error().message();
            EXPECT_EQ(*page, c.want) << c.entry;
        }
    }
}

//------------------------------------------------------------------------
// One source: what the parse refuses, and why (DESIGN 614)
//------------------------------------------------------------------------
TEST(StencilDefine, Refusals) {
    EXPECT_EQ(refusal(R"({{ template "nope" }})"), "no template of that name");
    EXPECT_EQ(refusal(R"({{ define "x" }}1{{ end }}{{ define "x" }}2{{ end }})"), "a template defined twice in one file");
    EXPECT_EQ(refusal(R"({{ if .a }}{{ define "x" }}1{{ end }}{{ end }})"), "a define at the top level only");
    EXPECT_EQ(refusal(R"({{ block "b" . }}{{ define "x" }}1{{ end }}{{ end }})"), "a define at the top level only");
    EXPECT_EQ(refusal(R"({{ define "x" }}a{{ else }}b{{ end }})"), "an else in a define or a block");
    EXPECT_EQ(refusal(R"({{ block "x" }}a{{ end }})"), "a block needs a value after its name");
    EXPECT_EQ(refusal(R"({{ template x }})"), "the name of a template, in quotes, was expected");
    EXPECT_EQ(refusal(R"({{ define }}{{ end }})"), "the name of a template, in quotes, was expected");
    EXPECT_EQ(refusal(R"({{ define "x" . }}{{ end }})"), "nothing may follow the name of a define");
    EXPECT_EQ(refusal(R"({{ define "x" }}never closed)"), "a block was left open");
    EXPECT_EQ(refusal(R"({{ template "x)"), "the action is not closed");
    // where: the keyword of the second define, after {{ define "x" }} (16
    // bytes), 1, {{ end }} (9) and "{{ " (3): byte 29, column 30
    auto twice = txt::stencil::parse(string(R"({{ define "x" }}1{{ end }}{{ define "x" }}2{{ end }})"));
    ASSERT_FALSE(twice.has_value());
    EXPECT_EQ(twice.error().offset(), 29u);
    EXPECT_EQ(twice.error().column(), 30u);
    EXPECT_TRUE(twice.error().file().empty());
}

TEST(StencilDefine, NamesMayHoldEscapesAndSpaces) {
    EXPECT_EQ(render_one(R"({{ define "a b\n" }}X{{ end }}{{ template "a b\n" }})"), "X");
    EXPECT_EQ(render_one(R"({{ define 'q' }}Q{{ end }}{{ template 'q' }})"), "Q");
    // an empty name is a name
    EXPECT_EQ(render_one(R"({{ define "" }}E{{ end }}[{{ template "" }}])"), "[E]");
}

TEST(StencilDefine, DefinesWriteNothingWhereTheyStand) {
    EXPECT_EQ(render_one(R"(a{{ define "x" }}never{{ end }}b)"), "ab");
    // only defines: an empty page, a program with a template of its own
    auto t = txt::stencil::parse(string(R"({{ define "x" }}X{{ end }})"));
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t->render(txt::value()), "");
    EXPECT_EQ(t->render(txt::value(), txt::stencil_options{}).value(), "");
}

TEST(StencilDefine, DotAndRootAreTheValueCalledWith) {
    txt::value data = txt::object{{"a", txt::object{{"b", "inner"}}}, {"b", "outer"}};
    // $ in the template is the value it was called with, as in Go
    EXPECT_EQ(render_one(R"({{ define "x" }}{{ .b }}/{{ $.b }}{{ end }}{{ template "x" .a }}|{{ $.b }})", data),
              "inner/inner|outer");
    // nothing given: nothing
    EXPECT_EQ(render_one(R"({{ define "x" }}[{{ . }}{{ $.b }}]{{ end }}{{ template "x" }})", data), "[]");
    // a literal, and a pipeline
    EXPECT_EQ(render_one(R"({{ define "x" }}<{{ . }}>{{ end }}{{ template "x" "lit" }}{{ template "x" .b | upper }})",
                         data),
              "<lit><OUTER>");
}

TEST(StencilDefine, BlocksDeepInsideATemplateAndAround) {
    // a call inside two loops into a template with loops of its own: the
    // room of the walk grows past the inline frames
    txt::value data = txt::object{{"rows", txt::list{txt::list{1, 2}, txt::list{3}}}};
    const char* src = R"({{ define "cell" }}{{ range .xs }}{{ with . }}{{ range $.ys }}{{ . }}{{ end }}{{ end }}{{ end }}{{ end }})"
                      R"({{ range .rows }}[{{ range . }}{{ template "cell" . }}{{ . }}{{ end }}]{{ end }})";
    EXPECT_EQ(render_one(src, data), "[12][3]");
}

TEST(StencilDefine, RecursionOverATree) {
    txt::value data = txt::object{{"tree", txt::object{
        {"name", "root"},
        {"kids", txt::list{
            txt::object{{"name", "a"}, {"kids", txt::list{}}},
            txt::object{{"name", "b"}, {"kids", txt::list{txt::object{{"name", "c"}}}}},
        }},
    }}};
    EXPECT_EQ(render_one(R"({{ define "t" }}{{ .name }}({{ range .kids }}{{ template "t" . }}{{ end }}){{ end }}{{ template "t" .tree }})",
                         data),
              "root(a()b(c()))");
}

TEST(StencilDefine, MutualRecursion) {
    // even/odd over a chain: each level calls the other template
    const char* src = R"({{ define "even" }}E{{ range .kids }}{{ template "odd" . }}{{ end }}{{ end }})"
                      R"({{ define "odd" }}O{{ range .kids }}{{ template "even" . }}{{ end }}{{ end }})"
                      R"({{ template "even" . }})";
    EXPECT_EQ(render_one(src, chain(4)), "EOEOE");
}

// max_depth: 256 calls inside one another render, the 257th is the error
// (a chain of depth d is d + 1 levels: the call of the main template and
// one a level). On a small stack in Debug and under the sanitizers too:
// the calls are frames of the walk's own room, never of the C++ stack
TEST(StencilDefine, DepthLimitAndNoRecursionOfTheStack) {
    small_stack::on_stack([] {
        auto t = txt::stencil::parse(string(R"({{ define "t" }}x{{ range .kids }}{{ template "t" . }}{{ end }}{{ end }}{{ template "t" . }})"));
        ASSERT_TRUE(t.has_value());
        auto fits = t->render(chain(255), txt::stencil_options{});
        ASSERT_TRUE(fits.has_value());
        EXPECT_EQ(fits->size(), 256u);
        auto deeper = t->render(chain(256), txt::stencil_options{});
        ASSERT_FALSE(deeper.has_value());
        EXPECT_EQ(deeper.error().message(), "templates called inside one another deeper than max_depth");
        // another limit, set by the caller
        auto two = t->render(chain(5), txt::stencil_options{.max_depth = 2});
        ASSERT_FALSE(two.has_value());
        EXPECT_TRUE(t->render(chain(1), txt::stencil_options{.max_depth = 2}).has_value());
        // the plain render goes no deeper than the default: a call past it
        // writes nothing
        EXPECT_EQ(t->render(chain(400)).size(), 256u);
        // a template that calls itself with no end
        auto forever = txt::stencil::parse(string(R"({{ define "r" }}{{ template "r" . }}{{ end }}{{ template "r" . }})"));
        ASSERT_TRUE(forever.has_value());
        EXPECT_FALSE(forever->render(txt::value(), txt::stencil_options{}).has_value());
        EXPECT_EQ(forever->render(txt::value()), "");
    }, size_t(128) << 10);
}

TEST(StencilDefine, EveryCallIsAStep) {
    auto t = txt::stencil::parse(string(R"({{ define "x" }}{{ end }}{{ template "x" }}{{ template "x" }})"));
    ASSERT_TRUE(t.has_value());
    // the main template: call, call, ret; each x: ret. 5 steps walked
    EXPECT_TRUE(t->render(txt::value(), txt::stencil_options{.max_steps = 5}).has_value());
    auto short_of = t->render(txt::value(), txt::stencil_options{.max_steps = 4});
    ASSERT_FALSE(short_of.has_value());
    EXPECT_EQ(short_of.error().message(), "the render took more steps than max_steps");
}

// The depth alone bounds no plain render: a template that calls itself
// twice is 2^256 calls within the depth of 256 (it ran past 20 s). The
// plain render enters at most the default max_steps (2^24) calls and the
// page ends there: each call writes an x before its own two, so the page
// is the count of the calls entered, 2^24 x's
TEST(StencilDefine, PlainRenderOfATwoWayRecursionEnds) {
    const char* src = R"({{ define "r" }}x{{ template "r" }}{{ template "r" }}{{ end }}{{ template "r" }})";
    auto t = txt::stencil::parse(string(src));
    ASSERT_TRUE(t.has_value());
    string page = t->render(txt::value());
    EXPECT_EQ(page.size(), size_t(1) << 24);
    EXPECT_EQ(page.as_string_view().find_first_not_of('x'), std::string_view::npos);
    auto h = txt::html_stencil::parse(string(src));
    ASSERT_TRUE(h.has_value());
    EXPECT_EQ(h->render(txt::value()).size(), size_t(1) << 24);
    // within limits: the steps' limit answers first
    EXPECT_FALSE(t->render(txt::value(), txt::stencil_options{}).has_value());
}

TEST(StencilDefine, RenderToReportsTheWholeSize) {
    auto t = txt::stencil::parse(string(R"({{ define "x" }}[{{ . }}]{{ end }}{{ range . }}{{ template "x" . }}{{ end }})"));
    ASSERT_TRUE(t.has_value());
    txt::value data = txt::list{"alpha", "beta"};
    EXPECT_EQ(t->render_to(slice<char>(), data), 13u);   // "[alpha][beta]"
    char room[4];
    EXPECT_EQ(t->render_to(span<char>(room, sizeof room), data), 13u);
    EXPECT_EQ(std::string_view(room, 4), "[alp");
}

//------------------------------------------------------------------------
// html_stencil: a template called from a context is read in it
//------------------------------------------------------------------------
TEST(HtmlStencilDefine, EscapedForTheCallersContext) {
    auto t = txt::html_stencil::parse(string(
        R"({{ define "v" }}{{ . }}{{ end }})"
        R"(<p>{{ template "v" .s }}</p><a title="{{ template "v" .s }}" href="/q?x={{ template "v" .s }}">)"
        R"(</a><script>var s = {{ template "v" .s }};</script>)"));
    ASSERT_TRUE(t.has_value()) << t.error().message();
    txt::value data = txt::object{{"s", "<i>&\""}};
    // text: entities; an attribute: Go's &#34; for the quote; a query: every
    // byte but the unreserved percent-encoded; a script: a JSON string with
    // < & as \u escapes (html/template's)
    EXPECT_EQ(t->render(data), "<p>&lt;i&gt;&amp;&#34;</p><a title=\"&lt;i&gt;&amp;&#34;\" href=\"/q?x=%3ci%3e%26%22\">"
                               "</a><script>var s = \"\\u003ci\\u003e\\u0026\\\"\";</script>");
}

// A deliberate difference from the oracle (module review txt, finding 15;
// DESIGN 1013): a call at the start of an unquoted attribute value is
// refused, where Go's html/template accepts it and writes the value escaped
// for an unquoted one (`<a title={{template "x" .}}>` with x writing "a
// onmouseover=alert(1)": title=a&#32;onmouseover&#61;alert(1), go1.27.1). The
// called template is read in the one context it is called in and must end
// in it (DESIGN 614 point 3); at the start of a value the context is not
// one yet — the next byte makes it a quoted or an unquoted value — so no
// reading of the callee is the reading of every page it may stand in, and
// the stricter answer is kept. After a byte of the value, or inside quotes,
// the call is read and escaped
TEST(HtmlStencilDefine, ACallAtTheStartOfAnUnquotedValueIsRefused) {
    EXPECT_EQ(html_refusal(R"({{ define "x" }}{{ . }}{{ end }}<a title={{ template "x" . }}>)"),
              "a template that ends in another HTML context than the one it is called in");
    auto set = txt::html_stencil_set::parse(
        files({{"page", R"(<a title={{ template "_x" . }}>)"}, {"_x", R"({{ . }})"}}));
    ASSERT_FALSE(set.has_value());
    EXPECT_EQ(set.error().message(), "a template that ends in another HTML context than the one it is called in");
    // a byte of the value first, or quotes: read and escaped (the unquoted
    // value's escaping, the quoted one's), as Go writes them
    const txt::value attack("a onmouseover=alert(1)");
    auto after = txt::html_stencil::parse(string(R"({{ define "x" }}{{ . }}{{ end }}<a title=a{{ template "x" . }}>)"));
    ASSERT_TRUE(after.has_value()) << after.error().message();
    EXPECT_EQ(after->render(attack), "<a title=aa&#32;onmouseover&#61;alert(1)>");
    auto quoted = txt::html_stencil::parse(string(R"({{ define "x" }}{{ . }}{{ end }}<a title="{{ template "x" . }}">)"));
    ASSERT_TRUE(quoted.has_value()) << quoted.error().message();
    EXPECT_EQ(quoted->render(attack), "<a title=\"a onmouseover=alert(1)\">");
}

TEST(HtmlStencilDefine, Refusals) {
    // a template that opens an element and does not close it in the context
    // it is called in
    EXPECT_EQ(html_refusal(R"({{ define "open" }}<a href="{{ end }}{{ template "open" }}x">)"),
              "a template that ends in another HTML context than the one it is called in");
    // an opening a call splits
    EXPECT_EQ(html_refusal(R"({{ define "s" }}*x*/{{ end }}<script>/{{ template "s" }}</script>)"),
              "a comment, a tag or a substitution of a script or a style that a template's call or end splits");
    // the main template still ends in text
    EXPECT_EQ(html_refusal(R"({{ define "x" }}{{ end }}<a title="{{ template "x" }})"),
              "the template ends inside a tag, an attribute, a script, a style or a comment");
}

TEST(HtmlStencilDefine, AfterACallInAScriptASlashIsAmbiguous) {
    // what the called template wrote is not looked at by the text after the
    // call: a / there could be a division or a pattern, as after branches
    auto t = txt::html_stencil::parse(string(R"({{ define "v" }}{{ . }}{{ end }}<script>x = {{ template "v" .n }} / 2;</script>)"));
    EXPECT_FALSE(t.has_value());
    auto ok = txt::html_stencil::parse(string(R"({{ define "v" }}{{ . }}{{ end }}<script>x = {{ template "v" .n }}; y = 1 / 2;</script>)"));
    ASSERT_TRUE(ok.has_value()) << ok.error().message();
    EXPECT_EQ(ok->render(txt::object{{"n", 3}}), "<script>x =  3 ; y = 1 / 2;</script>");
}

//------------------------------------------------------------------------
// The nonce of a Content Security Policy
//------------------------------------------------------------------------
TEST(HtmlStencilNonce, WrittenIntoTheTemplatesOwnScriptsAndStyles) {
    auto t = txt::html_stencil::parse(string(
        R"(<script>a()</script><style>p{}</style><SCRIPT type=module src="/m.js"></SCRIPT>)"
        R"(<!-- <script>never</script> --><script nonce="kept">b()</script><p>{{ .x }}</p><link rel=x>)"));
    ASSERT_TRUE(t.has_value()) << t.error().message();
    txt::value data = txt::object{{"x", "<script>c()</script>"}};
    const string nonce = "abcdefghijklmnop0123_-+/=";
    auto page = t->render(data, txt::html_render_options{.nonce = nonce});
    ASSERT_TRUE(page.has_value()) << page.error().message();
    // the comment is dropped (html_stencil drops comments), the tag of the
    // data is escaped text, the tag with a nonce of its own keeps it
    EXPECT_EQ(*page, "<script nonce=\"abcdefghijklmnop0123_-+/=\">a()</script>"
                     "<style nonce=\"abcdefghijklmnop0123_-+/=\">p{}</style>"
                     "<SCRIPT type=module src=\"/m.js\" nonce=\"abcdefghijklmnop0123_-+/=\"></SCRIPT>"
                     "<script nonce=\"kept\">b()</script><p>&lt;script&gt;c()&lt;/script&gt;</p><link rel=x>");
    // no nonce: the page of render(data)
    EXPECT_EQ(t->render(data, txt::html_render_options{}).value(), t->render(data));
}

TEST(HtmlStencilNonce, ATagAFieldSplits) {
    auto t = txt::html_stencil::parse(string(R"(<script src="{{ .u }}" async>x()</script><style/></style>)"));
    ASSERT_TRUE(t.has_value()) << t.error().message();
    auto page = t->render(txt::object{{"u", "/a.js"}}, txt::html_render_options{.nonce = "0123456789abcdef"});
    ASSERT_TRUE(page.has_value());
    EXPECT_EQ(*page, "<script src=\"/a.js\" async nonce=\"0123456789abcdef\">x()</script>"
                     "<style/ nonce=\"0123456789abcdef\"></style>");
}

TEST(HtmlStencilNonce, ABadNonceIsRefused) {
    auto t = txt::html_stencil::parse(string("<script>x()</script>"));
    ASSERT_TRUE(t.has_value());
    for (const char* bad : {"short", "0123456789abcde\"", "0123456789abcdef ", "0123456789abcde<"}) {
        auto page = t->render(txt::value(), txt::html_render_options{.nonce = bad});
        ASSERT_FALSE(page.has_value()) << bad;
        EXPECT_EQ(page.error().message(), "the nonce is not 16 to 128 characters of base64");
    }
    EXPECT_FALSE(t->render(txt::value(), txt::html_render_options{.nonce = string(std::string(129, 'a'))}).has_value());
    EXPECT_TRUE(t->render(txt::value(), txt::html_render_options{.nonce = string(std::string(128, 'a'))}).has_value());
    EXPECT_TRUE(t->render(txt::value(), txt::html_render_options{.nonce = string(std::string(16, 'a'))}).has_value());
}

TEST(HtmlStencilNonce, InACalledTemplateAndWithinLimits) {
    auto t = txt::html_stencil::parse(string(R"({{ define "js" }}<script>{{ . }}</script>{{ end }}{{ template "js" 1 }})"));
    ASSERT_TRUE(t.has_value()) << t.error().message();
    auto page = t->render(txt::value(), txt::html_render_options{.nonce = "AAAAAAAAAAAAAAAA"});
    ASSERT_TRUE(page.has_value());
    EXPECT_EQ(*page, "<script nonce=\"AAAAAAAAAAAAAAAA\"> 1 </script>");
    // the nonce counts against max_output: 25 bytes of it ( nonce="…"), 20
    // of the rest (<script>, " 1 ", </script>)
    auto exact = t->render(txt::value(), txt::html_render_options{.max_output = 45, .nonce = "AAAAAAAAAAAAAAAA"});
    EXPECT_TRUE(exact.has_value());
    auto over = t->render(txt::value(), txt::html_render_options{.max_output = 44, .nonce = "AAAAAAAAAAAAAAAA"});
    ASSERT_FALSE(over.has_value());
    EXPECT_EQ(over.error().message(), "the page is longer than max_output");
}

//------------------------------------------------------------------------
// Sets: the order of the lookup (DESIGN 614)
//------------------------------------------------------------------------
TEST(StencilSet, LookupOrderEntryThenRunningFileThenShared) {
    // "x" in all three: the entry's define, layout's, the shared file's
    auto fs = files({
        {"page", R"({{ define "x" }}page{{ end }}{{ template "layout" }})"},
        {"layout", R"({{ define "x" }}layout{{ end }}<{{ template "x" }}|{{ template "y" }}|{{ template "_s" }}>)"},
        {"_s", R"({{ define "y" }}shared-y{{ end }}{{ define "z" }}shared-z{{ end }}{{ template "x" }})"},
        {"other", R"({{ template "layout" }})"},
    });
    auto set = txt::stencil_set::parse(fs);
    ASSERT_TRUE(set.has_value()) << set.error().message();
    // page: x is the page's everywhere (also inside the shared file)
    EXPECT_EQ(set->render(string("page"), txt::value()).value(), "<page|shared-y|page>");
    // other defines nothing: layout's own x in layout, and in _s neither the
    // entry nor _s defines x, so the set's name "x"... no file is called x:
    // _s's call of x is left to entries that define it
    auto other = set->render(string("other"), txt::value());
    ASSERT_FALSE(other.has_value());
    EXPECT_EQ(other.error().message(), "no template of that name for the file rendered");
    EXPECT_EQ(other.error().file(), "_s");
    // a shared define renders by its name
    EXPECT_EQ(set->render(string("z"), txt::value()).value(), "shared-z");
    EXPECT_TRUE(set->contains(string("z")));
    EXPECT_FALSE(set->contains(string("x")));   // not shared: no entry
    EXPECT_FALSE(set->contains(string("y-not")));
}

TEST(StencilSet, TwoPagesDefineTheContentOfOneLayout) {
    auto fs = files({
        {"layout.html", R"(<main>{{ block "content" . }}default{{ end }}</main>)"},
        {"a.html", R"({{ define "content" }}A:{{ .v }}{{ end }}{{ template "layout.html" . }})"},
        {"b.html", R"({{ define "content" }}B:{{ .v }}{{ end }}{{ template "layout.html" . }})"},
    });
    auto set = txt::html_stencil_set::parse(fs);
    ASSERT_TRUE(set.has_value()) << set.error().message();
    txt::value data = txt::object{{"v", "<1>"}};
    EXPECT_EQ(set->render(string("a.html"), data).value(), "<main>A:&lt;1&gt;</main>");
    EXPECT_EQ(set->render(string("b.html"), data).value(), "<main>B:&lt;1&gt;</main>");
    EXPECT_EQ(set->render(string("layout.html"), data).value(), "<main>default</main>");
}

TEST(StencilSet, ABlockOverriddenByThePartialOfASharedFile) {
    // the layout's block "nav" has no define of the entry's or the layout's
    // other than its own body: the layout's own body is the running file's
    // define, which comes before the shared one
    auto fs = files({
        {"layout", R"([{{ block "nav" . }}own{{ end }}][{{ template "foot" }}])"},
        {"_parts", R"({{ define "nav" }}shared{{ end }}{{ define "foot" }}F{{ end }})"},
        {"page", R"({{ define "nav" }}mine{{ end }}{{ template "layout" }})"},
        {"plain", R"({{ template "layout" }})"},
    });
    auto set = txt::stencil_set::parse(fs);
    ASSERT_TRUE(set.has_value()) << set.error().message();
    EXPECT_EQ(set->render(string("page"), txt::value()).value(), "[mine][F]");
    EXPECT_EQ(set->render(string("plain"), txt::value()).value(), "[own][F]");
    // the shared define of the same name renders by its name
    EXPECT_EQ(set->render(string("nav"), txt::value()).value(), "shared");
}

TEST(StencilSet, Refusals) {
    auto undefined = txt::stencil_set::parse(files({{"a", "x"}, {"b", R"(
{{ template "nowhere" }})"}}));
    ASSERT_FALSE(undefined.has_value());
    EXPECT_EQ(undefined.error().message(), "no template of that name in the set");
    EXPECT_EQ(undefined.error().file(), "b");
    EXPECT_EQ(undefined.error().line(), 2u);
    auto bad = txt::stencil_set::parse(files({{"ok", "fine"}, {"broken", "{{ if }}"}}));
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().file(), "broken");
    auto twice = txt::stencil_set::parse(files({{"_a", R"({{ define "p" }}1{{ end }})"},
                                                {"_b", R"({{ define "p" }}2{{ end }})"}}));
    ASSERT_FALSE(twice.has_value());
    EXPECT_EQ(twice.error().message(), "a name of the set a shared file defines again");
    EXPECT_EQ(twice.error().file(), "_b");
    auto file_name = txt::stencil_set::parse(files({{"p", "x"}, {"dir/_b", R"({{ define "p" }}2{{ end }})"}}));
    ASSERT_FALSE(file_name.has_value());
    EXPECT_EQ(file_name.error().file(), "dir/_b");
    auto html = txt::html_stencil_set::parse(files({{"a", R"({{ template "_o" }}x">)"}, {"_o", R"(<a href=")"}}));
    ASSERT_FALSE(html.has_value());
    EXPECT_EQ(html.error().file(), "_o");
}

TEST(StencilSet, RenderOfWhatIsNotThere) {
    txt::stencil_set empty;
    auto none = empty.render(string("a"), txt::value());
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().message(), "no template of that name in the set");
    EXPECT_FALSE(empty.contains(string("a")));
    EXPECT_TRUE(empty.names().empty());
    EXPECT_FALSE(empty.render_to(slice<char>(), string("a"), txt::value()).has_value());
    txt::html_stencil_set html_empty;
    EXPECT_FALSE(html_empty.render(string(""), txt::value()).has_value());
    auto set = txt::stencil_set::parse(files({{"a", "A"}}));
    ASSERT_TRUE(set.has_value());
    EXPECT_FALSE(set->render(string("b"), txt::value()).has_value());
    EXPECT_FALSE(set->render(string(""), txt::value()).has_value());
    // a set of no files
    auto zero = txt::stencil_set::parse(txt::stencil_files());
    ASSERT_TRUE(zero.has_value());
    EXPECT_TRUE(zero->names().empty());
}

TEST(StencilSet, NamesContainsAndEquality) {
    auto fs = files({{"b.txt", "B"}, {"a.txt", "A"}, {"_p.txt", R"({{ define "zz" }}{{ end }}{{ define "m" }}{{ end }})"}});
    auto set = txt::stencil_set::parse(fs);
    ASSERT_TRUE(set.has_value());
    auto names = set->names();
    ASSERT_EQ(names.size(), 5u);
    EXPECT_EQ(names[0], "_p.txt");
    EXPECT_EQ(names[1], "a.txt");
    EXPECT_EQ(names[2], "b.txt");
    EXPECT_EQ(names[3], "m");
    EXPECT_EQ(names[4], "zz");
    txt::stencil_set copy = *set;
    EXPECT_TRUE(copy == *set);
    auto again = txt::stencil_set::parse(fs);
    EXPECT_FALSE(*again == *set);   // another parse, another set
    txt::stencil_set moved = std::move(copy);
    EXPECT_TRUE(moved == *set);
}

TEST(StencilSet, RenderToAndLimits) {
    auto set = txt::stencil_set::parse(files({{"p", R"({{ range . }}{{ template "_i" . }}{{ end }})"},
                                              {"_i", "<{{ . }}>"}}));
    ASSERT_TRUE(set.has_value()) << set.error().message();
    txt::value data = txt::list{1, 22, 333};
    EXPECT_EQ(set->render(string("p"), data).value(), "<1><22><333>");
    EXPECT_EQ(set->render_to(slice<char>(), string("p"), data).value(), 12u);
    char room[5];
    EXPECT_EQ(set->render_to(span<char>(room, sizeof room), string("p"), data).value(), 12u);
    EXPECT_EQ(std::string_view(room, 5), "<1><2");
    EXPECT_TRUE(set->render(string("p"), data, txt::stencil_options{.max_output = 12}).has_value());
    EXPECT_FALSE(set->render(string("p"), data, txt::stencil_options{.max_output = 11}).has_value());
    EXPECT_FALSE(set->render(string("p"), data, txt::stencil_options{.max_depth = 0}).has_value());
}

TEST(StencilSet, DataThroughAMapperView) {
    auto set = txt::stencil_set::parse(files({{"a", R"({{ .title }} ({{ .views }}){{ range .tags }} #{{ . }}{{ end }})"}}));
    ASSERT_TRUE(set.has_value());
    article x;
    x.title = "Sets";
    x.views = 7;
    x.tags.push_back("go");
    x.tags.push_back("c++");
    EXPECT_EQ(set->render(string("a"), x).value(), "Sets (7) #go #c++");
    auto renamed = mapper_view<article>({{"t", &article::title}});
    auto only = txt::stencil_set::parse(files({{"a", R"({{ .t }}|{{ .title }})"}}));
    EXPECT_EQ(only->render(string("a"), x, renamed).value(), "Sets|");
    auto html = txt::html_stencil_set::parse(files({{"a", R"(<b>{{ .title }}</b>)"}}));
    x.title = "<x>";
    EXPECT_EQ(html->render(string("a"), x).value(), "<b>&lt;x&gt;</b>");
}

TEST(StencilSet, HtmlNonceAndOptions) {
    auto set = txt::html_stencil_set::parse(files({{"p", R"({{ template "_h" }}<p>x</p>)"},
                                                   {"_h", R"(<style>b{}</style>)"}}));
    ASSERT_TRUE(set.has_value()) << set.error().message();
    EXPECT_EQ(set->render(string("p"), txt::value(), txt::html_render_options{.nonce = "ZZZZZZZZZZZZZZZZ"}).value(),
              "<style nonce=\"ZZZZZZZZZZZZZZZZ\">b{}</style><p>x</p>");
    EXPECT_EQ(set->render(string("p"), txt::value()).value(), "<style>b{}</style><p>x</p>");
    EXPECT_FALSE(set->render(string("p"), txt::value(), txt::html_render_options{.nonce = "bad nonce!"}).has_value());
}

TEST(StencilSet, HtmlPartialCalledInManyContextsIsCopiedOncePerContext) {
    // the same partial in text and in an attribute: two copies, each
    // escaped for its place
    auto set = txt::html_stencil_set::parse(files({
        {"p", R"(<i>{{ template "_q" .s }}</i><b title="{{ template "_q" .s }}">{{ template "_q" .s }}</b>)"},
        {"_q", R"([{{ . }}])"},
    }));
    ASSERT_TRUE(set.has_value()) << set.error().message();
    // html/template's escaping of ' in text and in a quoted value: &#39;
    // (and of " where it stands in either: &#34;)
    EXPECT_EQ(set->render(string("p"), txt::object{{"s", "'\""}}).value(),
              "<i>[&#39;&#34;]</i><b title=\"[&#39;&#34;]\">[&#39;&#34;]</b>");
    // a partial whose text would close the attribute it is called in
    auto closes = txt::html_stencil_set::parse(files({{"p", R"(<b title="{{ template "_q" }}">)"},
                                                      {"_q", R"(")"}}));
    ASSERT_FALSE(closes.has_value());
    EXPECT_EQ(closes.error().message(), "a template that ends in another HTML context than the one it is called in");
}

TEST(StencilSet, ErrorOfAFileInAPathIsNamed) {
    auto set = txt::html_stencil_set::parse(files({{"mail/a.html", "<p>ok</p>"}, {"mail/b.html", "<script>x(</p>"}}));
    ASSERT_FALSE(set.has_value());
    EXPECT_EQ(set.error().file(), "mail/b.html");
}

//------------------------------------------------------------------------
// Work: a parse is linear in the set where each file reaches little, and
// bounded where every file reaches much
//------------------------------------------------------------------------
namespace {
    // A shared file of n defines in a chain (d0 calls d1, ... d(n-1)
    // writes x) and a page that calls d0: every define is an entry, and the
    // reach of d0 is the whole chain
    txt::stencil_files shared_chain(size_t n, size_t pages = 1) {
        std::string chain;
        for (size_t k = 0; k + 1 < n; ++k) {
            chain += "{{ define \"d" + std::to_string(k) + "\" }}{{ template \"d" + std::to_string(k + 1)
                   + "\" }}{{ end }}";
        }
        chain += "{{ define \"d" + std::to_string(n - 1) + "\" }}x{{ end }}";
        txt::stencil_files fs;
        fs.insert_or_assign(string("_chain"), string(chain));
        for (size_t p = 0; p < pages; ++p) {
            fs.insert_or_assign(string("p" + std::to_string(p)), string(R"(<p>{{ template "d0" }}</p>)"));
        }
        return fs;
    }
}

// The entries of one file resolve every call alike (the entry's file
// decides), so the parse walks the reach once per file, with all its
// entries as roots: n defines of one shared file in a chain are read in
// time linear in n. The walk of each entry made it quadratic: 2 500 / 5 000
// / 10 000 defines took 0.39 / 1.6 / 6.7 s (html) and 0.23 / 0.98 / 4.1 s
// (plain); counted here (instructions, linearity.h), so a loaded machine
// does not decide it
TEST(StencilSetWork, ASharedChainIsWalkedOnce) {
    auto gen = [](size_t n) { return shared_chain(n); };
    EXPECT_LINEAR(gen, [](const txt::stencil_files& fs) { return txt::stencil_set::parse(fs).has_value(); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 15, .repeats = 3});
    EXPECT_LINEAR(gen, [](const txt::stencil_files& fs) { return txt::html_stencil_set::parse(fs).has_value(); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 15, .repeats = 3});
    // and what it reads renders (a chain within max_depth, 256)
    auto set = txt::html_stencil_set::parse(shared_chain(200));
    ASSERT_TRUE(set.has_value()) << set.error().message();
    EXPECT_EQ(set->render(string("p0"), txt::value()).value(), "<p>x</p>");
    EXPECT_EQ(set->render(string("d100"), txt::value()).value(), "x");
}

// Pages that each reach a long shared chain are a walk of the chain a page
// (the reach depends on the page's own defines): the walks of a parse,
// counted over every file — a template reached and a call followed, one
// each — stop at 2^24 (DESIGN 548 c), past which the parse is refused.
// A chain of 4 096 defines is 4 096 templates and 4 095 calls a page plus
// the page and its call: 8 193 a page; the chain's own file walks its 4 096
// defines and its empty main once (8 192): 2 046 pages fit, 2 100 do not
TEST(StencilSetWork, TheReachOfEveryFileIsBounded) {
    for (bool html : {false, true}) {
        auto parse = [&](const txt::stencil_files& fs) -> optional<txt::stencil_error> {
            if (html) {
                auto s = txt::html_stencil_set::parse(fs);
                return s ? nullopt : optional<txt::stencil_error>(s.error());
            }
            auto s = txt::stencil_set::parse(fs);
            return s ? nullopt : optional<txt::stencil_error>(s.error());
        };
        EXPECT_FALSE(parse(shared_chain(4096, 2000)).has_value()) << html;
        auto over = parse(shared_chain(4096, 2100));
        ASSERT_TRUE(over.has_value()) << html;
        EXPECT_EQ(over->message(), "the templates the files of the set reach pass 2^24, counted over every file");
    }
}

//------------------------------------------------------------------------
// Memory: a set's bytes grow with its files, a render's with its depth
//------------------------------------------------------------------------
// A file of 64 bytes holding one define and one call of a shared partial:
// its source (a managed string: 96), its state (144) and program (the
// steps, expressions and path in one buffer: about 100), its links (the
// object and its routines, calls and names: about 200), the set's entry
// (a name and an error: 80, in a vector doubled as it grows: 160), its
// defines and copies (a vector each: 48) and the parse's tables of the file
// (its name's number under the keyed hash, the walk's marks and calls:
// about 200): about 950, bounded at 1 280 (a fifth over and some). Measured
// (Debug): 1 012 peak, 1 176 allocated a file; allocated bounded at 1 472.
// Managed memory: counted in Debug; Release has no managed counter and skips
TEST(StencilSetMemory, BytesAFile) {
    auto gen = [](size_t n) {
        txt::stencil_files fs;
        fs.insert_or_assign(string("_p"), string(R"({{ define "part" }}<{{ . }}>{{ end }})"));
        for (size_t k = 0; k < n; ++k) {
            fs.insert_or_assign(string(std::to_string(1000000 + k)), string(R"({{ define "c" }}xx{{ end }}{{ template "part" .x }})"));
        }
        return fs;
    };
    auto f = [](const txt::stencil_files& fs) { return txt::stencil_set::parse(fs); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1280, .allocated_per_unit = 1472});
}

// A recursion of depth d: per level, the room of the walk (a dot, a frame
// of a loop, three kept values of 32 bytes, a call's return of 48: about
// 240 bytes), doubled at its growth: at a growth the old room and the new
// one, three times a level's (768 bytes at most), and all rooms made
// together under four times (1024)
TEST(StencilSetMemory, RenderOfARecursionIsLinearInItsDepth) {
    auto gen = [](size_t n) { return chain(n); };
    auto f = [](const txt::value& data) {
        auto t = txt::stencil::parse(string(R"({{ define "t" }}{{ range .kids }}{{ template "t" . }}{{ end }}{{ end }}{{ template "t" . }})"));
        return t->render(data, txt::stencil_options{});
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 50, .factor = 4, .peak_per_unit = 768,
                                                           .allocated_per_unit = 1024});
}

// fix-txt-fuzz-bounds (DESIGN 946): the render's call room is bounded by the
// program, not by max_steps. A template that calls itself inside D blocks
// opens D blocks on the room at every call, and the calls go max_depth (256)
// deep, so the room held 256 x D blocks — 750 KB of source rendered into
// 1.6 GB, about 2.4 KB a source byte, bounded only by max_steps (2^24
// calls). Now the room holds at most 4 open blocks a step of the program
// (CallRoomPerStep, stencil_state.h) and a call past it writes nothing, as a
// call past max_depth does: the room is linear in the source and small. The
// source is D ranges around a self-call that keeps the whole data ($), so
// each call opens one more loop; the unit is one level of nesting (~25
// source bytes). n against 4n, the incremental peak in Debug is 2 690 bytes
// a level new (~108 a source byte), 54 507 a level on the base library
// 1e5aba146 (~2 180 a source byte): a bound of 8 192 a level fails on the
// old code and passes the new
TEST(StencilSetMemory, RenderRoomIsBoundedByTheProgram) {
    auto gen = [](size_t n) {
        std::string s = "{{ define \"a\" }}";
        for (size_t k = 0; k < n; ++k) {
            s += "{{ range $.xs }}";
        }
        s += "x{{ template \"a\" $ }}";
        for (size_t k = 0; k < n; ++k) {
            s += "{{ end }}";
        }
        s += "{{ end }}{{ template \"a\" . }}";
        return string(std::string_view(s));
    };
    auto f = [](const string& src) {
        auto t = txt::stencil::parse(src);
        return t->render(txt::object{{"xs", txt::list{1}}});
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 2000, .factor = 4, .peak_per_unit = 8192,
                                                           .allocated_per_unit = 16384});
}

// fix-txt-fuzz-bounds (DESIGN 946): the limited render answers the room's
// bound as a stencil_error, as it answers max_depth, and the plain render
// writes nothing past it, as past max_depth; a render that stays under the
// room is unchanged in its output. A template of depth d that calls itself
// fits while its open blocks stay under 4 a step of its program
TEST(StencilDefine, DeepSelfCallRoomBoundary) {
    auto src = [](size_t d) {
        std::string s = "{{ define \"a\" }}";
        for (size_t k = 0; k < d; ++k) {
            s += "{{ range $.xs }}";
        }
        s += "x{{ template \"a\" $ }}";
        for (size_t k = 0; k < d; ++k) {
            s += "{{ end }}";
        }
        s += "{{ end }}{{ template \"a\" . }}";
        return string(std::string_view(s));
    };
    txt::value data = txt::object{{"xs", txt::list{1}}};
    // shallow blocks: the room holds far under its bound, the call goes
    // max_depth deep, the page is one 'x' a level (256 by default)
    auto shallow = txt::stencil::parse(src(1));
    ASSERT_TRUE(shallow.has_value());
    EXPECT_EQ(shallow->render(data).size(), 256u);
    // a limited render of a deep self-call stops with the room's error, not
    // the output or the steps
    auto deep = txt::stencil::parse(src(20000));
    ASSERT_TRUE(deep.has_value());
    auto limited = deep->render(data, txt::stencil_options{});
    ASSERT_FALSE(limited.has_value());
    EXPECT_NE(std::string_view(limited.error().message().as_string_view()).find("open blocks"),
              std::string_view::npos);
    // the plain render writes nothing past the room, and ends (it does not run
    // out to max_steps); its page is the levels that fit
    string page = deep->render(data);
    EXPECT_LT(page.size(), 256u);
}

// fix-txt-fuzz-bounds round 1 (DESIGN 946): a with opens a block without a
// loop's frame (a dot and the value it holds), so the room's first bound,
// on the frames alone, let a template calling itself inside D withs grow the
// room by D a call up to max_depth: 630 KB of source rendered into 1.07 GB.
// The bound counts the dots, which a with pushes as a range does. The unit
// is one level of nesting ("{{ with $ }}" and its end, 21 source bytes); n
// against 4n, the incremental peak in Debug is 37 784 bytes a level on the
// base library and 1 346 on the new: the bound of 8 192 a level fails on the
// old code and passes the new
namespace {
    string self_call_in_withs(size_t d) {
        std::string s = "{{ define \"a\" }}";
        for (size_t k = 0; k < d; ++k) {
            s += "{{ with $ }}";
        }
        s += "x{{ template \"a\" $ }}";
        for (size_t k = 0; k < d; ++k) {
            s += "{{ end }}";
        }
        s += "{{ end }}{{ template \"a\" . }}";
        return string(std::string_view(s));
    }
}

TEST(StencilSetMemory, RenderRoomOfWithsIsBoundedByTheProgram) {
    auto f = [](const string& src) {
        auto t = txt::stencil::parse(src);
        return t->render(txt::object{{"xs", txt::list{1}}});
    };
    EXPECT_MEMORY_LINEAR(self_call_in_withs, f,
                         memory_linearity::Options{.n = 2000, .factor = 4, .peak_per_unit = 8192,
                                                   .allocated_per_unit = 16384});
}

TEST(StencilDefine, DeepSelfCallInWithsRoomBoundary) {
    txt::value data = txt::object{{"xs", txt::list{1}}};
    // shallow withs: the call goes max_depth deep, one 'x' a level
    auto shallow = txt::stencil::parse(self_call_in_withs(1));
    ASSERT_TRUE(shallow.has_value());
    EXPECT_EQ(shallow->render(data).size(), 256u);
    // 31 withs a level still fit all 256 levels (the room's sufficient
    // condition on the pages: at most 32 blocks a level): the plain page
    // is whole, and the limited render of this endless self-call stops at
    // max_depth, not at the room
    auto fits = txt::stencil::parse(self_call_in_withs(31));
    ASSERT_TRUE(fits.has_value());
    EXPECT_EQ(fits->render(data).size(), 256u);
    auto fits_limited = fits->render(data, txt::stencil_options{});
    ASSERT_FALSE(fits_limited.has_value());
    std::string_view why = fits_limited.error().message().as_string_view();
    EXPECT_NE(why.find("max_depth"), std::string_view::npos);
    EXPECT_EQ(why.find("open blocks"), std::string_view::npos);
    // deep withs: the limited render stops with the room's error (not
    // max_depth's), the plain one writes nothing past the room and ends
    auto deep = txt::stencil::parse(self_call_in_withs(20000));
    ASSERT_TRUE(deep.has_value());
    auto limited = deep->render(data, txt::stencil_options{});
    ASSERT_FALSE(limited.has_value());
    EXPECT_NE(std::string_view(limited.error().message().as_string_view()).find("open blocks"),
              std::string_view::npos);
    string page = deep->render(data);
    EXPECT_LT(page.size(), 256u);
}
