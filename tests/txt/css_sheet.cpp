//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The stylesheet half of txt::css (DESIGN 615): the tokens of CSS Syntax
// Level 3, a stylesheet as its "parse a stylesheet" reads it, minify_css and
// inline_css, and css_selector's specificity. The CSS Syntax test suite is
// not on disk: each expected value is derived by hand from the standard's
// algorithms (4.3 for the tokens, 5 for the rules), its section named; the
// named colours are WebKit's (tools/css_colors_oracle.py).
#include <tests/types.h>
#include <tests/txt/css_colors_tests.h>

#include <sgcl/txt/css.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <clocale>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using K = txt::css_token_kind;

    struct Tok {
        K kind;
        std::string text;
    };

    std::vector<Tok> tokens(const char* s) {
        auto t = txt::css_tokens(string(s));
        EXPECT_TRUE(t.has_value());
        std::vector<Tok> out;
        if (!t) {
            return out;
        }
        std::string_view v(s);
        size_t at = 0;
        for (const auto& x : *t) {
            EXPECT_EQ(x.begin, at) << s;   // they follow one another
            at = x.end;
            out.push_back({x.kind, std::string(v.substr(x.begin, x.end - x.begin))});
        }
        EXPECT_EQ(at, v.size()) << s;      // and cover the text
        return out;
    }

    txt::css_token first(const char* s) {
        auto t = txt::css_tokens(string(s));
        return t && !t->empty() ? (*t)[0] : txt::css_token();
    }

    std::string minify(const char* s, const txt::css_minify_options& o = {}) {
        return std::string(txt::minify_css(string(s), o).as_string_view());
    }

    std::string inlined(const char* html, const char* css = "", const txt::css_inline_options& o = {}) {
        return std::string(txt::inline_css(string(html), string(css), o).as_string_view());
    }

    bool same(const std::vector<Tok>& a, std::initializer_list<std::pair<K, const char*>> b) {
        if (a.size() != b.size()) {
            return false;
        }
        size_t k = 0;
        for (auto& [kind, text] : b) {
            if (a[k].kind != kind || a[k].text != text) {
                return false;
            }
            ++k;
        }
        return true;
    }
}

//------------------------------------------------------------------------
// Tokens (CSS Syntax 3, 4.3)
//------------------------------------------------------------------------
TEST(CssTokens, Kinds) {
    EXPECT_TRUE(same(tokens("a f( @media #x #1 : ; , [ ] ( ) { }"),
                     {{K::ident, "a"}, {K::whitespace, " "}, {K::function, "f("}, {K::whitespace, " "},
                      {K::at_keyword, "@media"}, {K::whitespace, " "}, {K::hash, "#x"}, {K::whitespace, " "},
                      {K::hash, "#1"}, {K::whitespace, " "}, {K::colon, ":"}, {K::whitespace, " "},
                      {K::semicolon, ";"}, {K::whitespace, " "}, {K::comma, ","}, {K::whitespace, " "},
                      {K::open_square, "["}, {K::whitespace, " "}, {K::close_square, "]"}, {K::whitespace, " "},
                      {K::open_paren, "("}, {K::whitespace, " "}, {K::close_paren, ")"}, {K::whitespace, " "},
                      {K::open_curly, "{"}, {K::whitespace, " "}, {K::close_curly, "}"}}));
    // a hash is "id" when what follows # would start an identifier (4.3.1)
    EXPECT_TRUE(first("#x").id);
    EXPECT_FALSE(first("#1").id);
    EXPECT_TRUE(first("#-x").id);
    EXPECT_TRUE(same(tokens("<!-- -->"), {{K::cdo, "<!--"}, {K::whitespace, " "}, {K::cdc, "-->"}}));
    EXPECT_TRUE(same(tokens("# @ $ \\\n"), {{K::delim, "#"}, {K::whitespace, " "}, {K::delim, "@"}, {K::whitespace, " "},
                                            {K::delim, "$"}, {K::whitespace, " "}, {K::delim, "\\"},
                                            {K::whitespace, "\n"}}));
    EXPECT_TRUE(same(tokens("a/* c */b"), {{K::ident, "a"}, {K::comment, "/* c */"}, {K::ident, "b"}}));
    EXPECT_TRUE(same(tokens("/* open"), {{K::comment, "/* open"}}));
}

TEST(CssTokens, Numbers) {
    // 4.3.12: the value and the type flag
    auto n = first("1e3");
    EXPECT_EQ(n.kind, K::number);
    EXPECT_EQ(n.number, 1000);
    EXPECT_FALSE(n.integer);
    auto half = first("+.5");
    EXPECT_EQ(half.kind, K::number);
    EXPECT_EQ(half.number, 0.5);
    auto zero = first("-0");
    EXPECT_EQ(zero.kind, K::number);
    EXPECT_TRUE(zero.integer);
    EXPECT_TRUE(std::signbit(zero.number));
    auto px = first("12px");
    EXPECT_EQ(px.kind, K::dimension);
    EXPECT_EQ(px.number, 12);
    EXPECT_TRUE(px.integer);
    EXPECT_EQ(first("50%").kind, K::percentage);
    // 1e with no digit after: a dimension of unit e
    EXPECT_TRUE(same(tokens("1e"), {{K::dimension, "1e"}}));
    EXPECT_TRUE(same(tokens("1e+"), {{K::dimension, "1e"}, {K::delim, "+"}}));
    EXPECT_TRUE(same(tokens("1.5.5"), {{K::number, "1.5"}, {K::number, ".5"}}));
    EXPECT_TRUE(same(tokens("- -a --b -1"), {{K::delim, "-"}, {K::whitespace, " "}, {K::ident, "-a"},
                                             {K::whitespace, " "}, {K::ident, "--b"}, {K::whitespace, " "},
                                             {K::number, "-1"}}));
    EXPECT_TRUE(same(tokens("+ +a"), {{K::delim, "+"}, {K::whitespace, " "}, {K::delim, "+"}, {K::ident, "a"}}));
    EXPECT_TRUE(same(tokens("1px-2"), {{K::dimension, "1px-2"}}));
}

TEST(CssTokens, StringsAndEscapes) {
    EXPECT_TRUE(same(tokens(R"("a\"b" 'c')"), {{K::string, R"("a\"b")"}, {K::whitespace, " "}, {K::string, "'c'"}}));
    // a line feed ends a string as a bad one, not consumed (4.3.5)
    EXPECT_TRUE(same(tokens("\"ab\ncd\""), {{K::bad_string, "\"ab"}, {K::whitespace, "\n"}, {K::ident, "cd"},
                                            {K::string, "\""}}));
    // an escaped line feed continues the string
    EXPECT_TRUE(same(tokens("\"a\\\nb\""), {{K::string, "\"a\\\nb\""}}));
    // the end of the text ends a string
    EXPECT_TRUE(same(tokens("'open"), {{K::string, "'open"}}));
    // hex escapes take one white space after them (4.3.7)
    EXPECT_TRUE(same(tokens("\\31 a b"), {{K::ident, "\\31 a"}, {K::whitespace, " "}, {K::ident, "b"}}));
    EXPECT_TRUE(same(tokens("a\\:b"), {{K::ident, "a\\:b"}}));
    // CR LF is one line feed of the preprocessed text
    EXPECT_TRUE(same(tokens("a\r\n\fb"), {{K::ident, "a"}, {K::whitespace, "\r\n\f"}, {K::ident, "b"}}));
    // NUL and bytes past ASCII are U+FFFD and letters of identifiers
    std::string nul("a\0b", 3);
    auto t = txt::css_tokens(string(std::string_view(nul)));
    ASSERT_TRUE(t.has_value());
    EXPECT_EQ(t->size(), 1u);
    EXPECT_TRUE(same(tokens("żółw"), {{K::ident, "żółw"}}));
}

// The scans of white space, identifiers and strings go sixteen bytes at a
// time (c1-g2-fix2): runs of every length from 0 to 80 at every offset of a
// block, each ended by what ends it (CSS Syntax 3, 4.3.5, 4.3.11), the
// escapes and line feeds in them read as one byte at a time reads them
TEST(CssTokens, LongRunsAtEveryLength) {
    const std::string ws = " \t\r\n\f";
    for (size_t k = 1; k <= 80; ++k) {
        std::string w;
        for (size_t m = 0; m < k; ++m) {
            w += ws[m % ws.size()];
        }
        const std::string a = "a" + w + "b";
        EXPECT_TRUE(same(tokens(a.c_str()), {{K::ident, "a"}, {K::whitespace, w.c_str()}, {K::ident, "b"}})) << k;
    }
    for (size_t k = 0; k <= 80; ++k) {
        // an identifier: letters, digits, - and _, bytes past ASCII, an escape
        // in the middle; it ends at the first byte of none of them
        std::string id(k, 'x');
        id += "\\41 ";
        for (size_t m = 0; m < k; ++m) {
            id += "_-9Zż"[m % 5];
        }
        const std::string a = id + "(" + std::string(k, 'q') + "+";
        EXPECT_TRUE(same(tokens(a.c_str()), {{K::function, (id + "(").c_str()}, {K::ident, std::string(k, 'q').c_str()},
                                             {K::delim, "+"}})
                    || (k == 0 && same(tokens(a.c_str()), {{K::function, (id + "(").c_str()}, {K::delim, "+"}})))
            << k;
        // a string: bytes past ASCII, the other quote, an escaped quote, up to its own quote
        std::string str = "\"";
        for (size_t m = 0; m < k; ++m) {
            str += "é";
        }
        str += "'\\\"" + std::string(k, 'z') + "\"";
        const std::string b = str + "x";
        EXPECT_TRUE(same(tokens(b.c_str()), {{K::string, str.c_str()}, {K::ident, "x"}})) << k;
        // a line feed ends it as a bad string
        const std::string bad = "'" + std::string(k, 'a') + "\r\nb";
        EXPECT_TRUE(same(tokens(bad.c_str()), {{K::bad_string, ("'" + std::string(k, 'a')).c_str()},
                                               {K::whitespace, "\r\n"}, {K::ident, "b"}}))
            << k;
    }
}

TEST(CssTokens, Urls) {
    EXPECT_TRUE(same(tokens("url(a.png)"), {{K::url, "url(a.png)"}}));
    EXPECT_TRUE(same(tokens("URL(  a.png  )"), {{K::url, "URL(  a.png  )"}}));
    // a quote after url(: a function and a string (4.3.4)
    EXPECT_TRUE(same(tokens("url( 'x' )"), {{K::function, "url("}, {K::whitespace, " "}, {K::string, "'x'"},
                                            {K::whitespace, " "}, {K::close_paren, ")"}}));
    EXPECT_TRUE(same(tokens("url(  \"x\")"), {{K::function, "url( "}, {K::whitespace, " "}, {K::string, "\"x\""},
                                              {K::close_paren, ")"}}));
    // white space inside, a quote, a ( : a bad url to the next )
    EXPECT_TRUE(same(tokens("url(a b) c"), {{K::bad_url, "url(a b)"}, {K::whitespace, " "}, {K::ident, "c"}}));
    EXPECT_TRUE(same(tokens("url(a\"b) c"), {{K::bad_url, "url(a\"b)"}, {K::whitespace, " "}, {K::ident, "c"}}));
    EXPECT_TRUE(same(tokens("url(a(b) c"), {{K::bad_url, "url(a(b)"}, {K::whitespace, " "}, {K::ident, "c"}}));
    EXPECT_TRUE(same(tokens("url(a\\)b)"), {{K::url, "url(a\\)b)"}}));
    EXPECT_TRUE(same(tokens("url(open"), {{K::url, "url(open"}}));
    // url spelled with escapes is url
    EXPECT_TRUE(same(tokens("u\\72l(x)"), {{K::url, "u\\72l(x)"}}));
}

TEST(CssTokens, MaxTokens) {
    EXPECT_TRUE(txt::css_tokens(string("a b"), 3).has_value());
    auto over = txt::css_tokens(string("a b"), 2);
    ASSERT_FALSE(over.has_value());
    EXPECT_TRUE(txt::css_tokens(string(""), 0).has_value());
    EXPECT_TRUE(txt::css_tokens(string(""))->empty());
}

//------------------------------------------------------------------------
// The stylesheet (CSS Syntax 3, 5)
//------------------------------------------------------------------------
TEST(CssStylesheet, RulesAndDeclarations) {
    auto s = txt::css_stylesheet::parse(string("a, b > c { color : red ; margin:0!important; x: y ! IMPORTANT }\n"
                                               "@import url(x.css) screen;"));
    auto r = s.rules();
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(s.size(), 2u);
    EXPECT_EQ(r[0].kind, txt::css_rule_kind::style);
    EXPECT_EQ(r[0].prelude, "a, b > c");
    ASSERT_EQ(r[0].declarations.size(), 3u);
    EXPECT_EQ(r[0].declarations[0].name, "color");
    EXPECT_EQ(r[0].declarations[0].value, "red");
    EXPECT_FALSE(r[0].declarations[0].important);
    EXPECT_EQ(r[0].declarations[1].value, "0");
    EXPECT_TRUE(r[0].declarations[1].important);
    EXPECT_EQ(r[0].declarations[2].value, "y");
    EXPECT_TRUE(r[0].declarations[2].important);
    EXPECT_EQ(r[1].kind, txt::css_rule_kind::at);
    EXPECT_EQ(r[1].name, "import");
    EXPECT_EQ(r[1].prelude, "url(x.css) screen");
    EXPECT_FALSE(r[1].has_block);
    EXPECT_TRUE(s.errors().empty());
}

TEST(CssStylesheet, AtRulesByTheirGrammar) {
    auto s = txt::css_stylesheet::parse(string(
        "@media screen { a { b: c } @supports (x: y) { d { e: f } } }"
        "@font-face { font-family: F; src: url(f.woff) }"
        "@keyframes k { from { opacity: 0 } 50% { opacity: .5 } }"
        "@whatever x { anything ; goes { here } }"));
    auto r = s.rules();
    // media, a, supports, d, font-face, keyframes, from, 50%, whatever
    ASSERT_EQ(r.size(), 9u);
    EXPECT_EQ(s.size(), 4u);
    // @media: rules nested, a rule's parent and descendants
    EXPECT_EQ(r[0].name, "media");
    EXPECT_EQ(r[0].descendants, 3u);
    EXPECT_EQ(r[1].prelude, "a");
    EXPECT_EQ(r[1].parent, 0u);
    EXPECT_EQ(r[2].name, "supports");
    EXPECT_EQ(r[2].prelude, "(x: y)");
    EXPECT_EQ(r[3].parent, 2u);
    EXPECT_EQ(r[3].declarations[0].name, "e");
    // @font-face: declarations
    EXPECT_EQ(r[4].name, "font-face");
    ASSERT_EQ(r[4].declarations.size(), 2u);
    EXPECT_EQ(r[4].declarations[1].value, "url(f.woff)");
    EXPECT_EQ(r[4].parent, txt::css_rule::npos);
    // @keyframes: keyframes of declarations
    EXPECT_EQ(r[5].descendants, 2u);
    EXPECT_EQ(r[6].prelude, "from");
    EXPECT_EQ(r[7].prelude, "50%");
    EXPECT_EQ(r[7].declarations[0].value, ".5");
    // an at-rule of no grammar known: its block's text
    EXPECT_EQ(r[8].name, "whatever");
    EXPECT_EQ(r[8].block, " anything ; goes { here } ");
    EXPECT_TRUE(r[8].declarations.empty());
}

TEST(CssStylesheet, NestedStyleRules) {
    // CSS Nesting: a rule in a style rule's block; a declaration whose value
    // is a block among other values is a rule (CSS Syntax ED); a custom
    // property's value may be a block
    auto s = txt::css_stylesheet::parse(string(".a { color: red; &:hover { color: blue } b:focus { x: y } --v: { 1 }; .c { d: e } }"));
    auto r = s.rules();
    ASSERT_EQ(r.size(), 4u);
    EXPECT_EQ(r[0].descendants, 3u);
    ASSERT_EQ(r[0].declarations.size(), 2u);
    EXPECT_EQ(r[0].declarations[1].name, "--v");
    EXPECT_EQ(r[0].declarations[1].value, "{ 1 }");
    EXPECT_EQ(r[1].prelude, "&:hover");
    EXPECT_EQ(r[2].prelude, "b:focus");
    EXPECT_EQ(r[3].prelude, ".c");
    for (size_t k = 1; k < 4; ++k) {
        EXPECT_EQ(r[k].parent, 0u);
    }
}

TEST(CssStylesheet, ErrorsRecovered) {
    // a declaration with no colon is dropped to its ; (5.4.5)
    auto s = txt::css_stylesheet::parse(string("@font-face { color red; b: c }"));
    ASSERT_EQ(s.rules().size(), 1u);
    ASSERT_EQ(s.rules()[0].declarations.size(), 1u);
    EXPECT_EQ(s.rules()[0].declarations[0].name, "b");
    ASSERT_EQ(s.errors().size(), 1u);
    EXPECT_EQ(s.errors()[0].offset, 13u);
    // a block the end closes
    auto open = txt::css_stylesheet::parse(string("a { b: c"));
    ASSERT_EQ(open.rules().size(), 1u);
    EXPECT_EQ(open.rules()[0].declarations[0].value, "c");
    EXPECT_EQ(open.errors().size(), 1u);
    // a prelude that reaches the end: no rule
    auto none = txt::css_stylesheet::parse(string("a { b: c } d e"));
    EXPECT_EQ(none.rules().size(), 1u);
    EXPECT_EQ(none.errors().size(), 1u);
    // CDO and CDC at the top level are passed over
    EXPECT_EQ(txt::css_stylesheet::parse(string("<!-- a { } -->")).rules().size(), 1u);
    // a } at the top level begins a rule's prelude
    auto stray = txt::css_stylesheet::parse(string("} a { b: c }"));
    ASSERT_EQ(stray.rules().size(), 1u);
    EXPECT_EQ(stray.rules()[0].prelude, "} a");
    // a nested rule that a ; ends before its block
    auto semi = txt::css_stylesheet::parse(string("a { .b; c: d }"));
    ASSERT_EQ(semi.rules().size(), 1u);
    EXPECT_EQ(semi.rules()[0].declarations.size(), 1u);
}

TEST(CssStylesheet, DepthAndTokens) {
    std::string deep;
    for (int i = 0; i < 1100; ++i) {
        deep += "@media x {";
    }
    deep += "a { b: c }";
    for (int i = 0; i < 1100; ++i) {
        deep += "}";
    }
    auto s = txt::css_stylesheet::parse(string(deep));
    // 1024 blocks are read; the 1025th is kept as its text
    EXPECT_EQ(s.rules().size(), 1025u);
    EXPECT_FALSE(s.rules()[1024].block.empty());
    EXPECT_FALSE(s.errors().empty());
    auto cut = txt::css_stylesheet::parse(string("a { b: c } d { e: f }"), txt::css_parse_options{.max_tokens = 9});
    EXPECT_EQ(cut.rules().size(), 1u);
    EXPECT_FALSE(cut.errors().empty());
}

TEST(CssStylesheet, ToStringIsCanonical) {
    const char* text = "a,b{color:red;margin:0!important} @media x { .y { z: 1 } } @import 'q';";
    auto s = txt::css_stylesheet::parse(string(text));
    const char* want = "a,b {\n  color: red;\n  margin: 0 !important;\n}\n@media x {\n  .y {\n    z: 1;\n  }\n}\n"
                       "@import 'q';\n";
    EXPECT_EQ(s.to_string(), want);
    EXPECT_EQ(txt::css_stylesheet::parse(s.to_string()).to_string(), want);
    // tokens that would run on past where they stand are closed
    auto open = txt::css_stylesheet::parse(string("a { content: \"x"));
    EXPECT_EQ(open.to_string(), "a {\n  content: \"x\";\n}\n");
    EXPECT_EQ(txt::css_stylesheet().to_string(), "");
    EXPECT_EQ(txt::css_stylesheet().size(), 0u);
}

// What the fuzzing found (2026-10-18): a text written back that read
// otherwise — a bracket the end closed swallowing what follows it, a bad
// string's line end or a backslash's lost (a space joins two strings, or
// escapes), a hex escape's own white space grown at each round, a cut escape,
// a licence comment inside a prelude copied twice. Each written back must read
// as itself, and minify twice must be minify once
// to_string indents two spaces a level up to 16 levels: past them a line
// would cost its depth (1 000 nested "a{" of 2 bytes each were 2 MB, 667
// times the sheet). Each level is now at most an opening line of 32 + 4
// bytes and a closing one of 32 + 2: 70 bytes a level of 2 bytes
TEST(CssStylesheet, ToStringIsLinearInTheDepth) {
    std::string deep;
    for (int i = 0; i < 1000; ++i) {
        deep += "a{";
    }
    string written = txt::css_stylesheet::parse(string(deep)).to_string();
    EXPECT_LE(written.size(), 70u * 1000);
    EXPECT_EQ(txt::css_stylesheet::parse(written).to_string(), written);
    EXPECT_EQ(txt::css_stylesheet::parse(string("a{b{c{d:e}}}")).to_string(),
              "a {\n  b {\n    c {\n      d: e;\n    }\n  }\n}\n");
}

TEST(CssStylesheet, WrittenBackReadsTheSame) {
    const std::string_view cases[] = {
        "{d:(", "a{b:[c", "@\\b%", "@\\", "\\1{", "\\b{", "a { content: \"x\\", "@e\"a\\",
        "@f'\n/*", "@m\\\x0c/*", ";\n\\\x0c-{", "@e#\\e\n/*", "@k/*!", "/**/@t/*!", "@l\"\x0c\"\t",
        "@m)\\ /*", "@f:\x0c'\x0c/*", "a{b:url(x y}",
    };
    for (std::string_view c : cases) {
        string text{c};
        string written = txt::css_stylesheet::parse(text).to_string();
        EXPECT_EQ(txt::css_stylesheet::parse(written).to_string(), written) << c;
        string small = txt::minify_css(text);
        EXPECT_EQ(txt::minify_css(small), small) << c;
    }
}

//------------------------------------------------------------------------
// minify_css
//------------------------------------------------------------------------
TEST(CssMinify, SpacesAndComments) {
    EXPECT_EQ(minify("a , b > c  d { color : red ; }"), "a,b>c d{color:red}");
    EXPECT_EQ(minify("/* x */ a { b : c }  /*! license */"), "/*! license */a{b:c}");
    EXPECT_EQ(minify("/*! license */ a{}", {.keep_license_comments = false}), "a{}");
    // a comment between two tokens that would run together stays
    EXPECT_EQ(minify("a { b: x/**/y }"), "a{b:x/**/y}");
    // calc's + and - keep their spaces; a descendant combinator its one
    EXPECT_EQ(minify("a { width: calc( 100% - 2px + 1em ) }"), "a{width:calc(100% - 2px + 1em)}");
    EXPECT_EQ(minify(".a .b, .c>.d { x: y }"), ".a .b,.c>.d{x:y}");
    // a function after a word in a prelude is another token
    EXPECT_EQ(minify("@media screen and (min-width : 100px) { a { b: c } }"),
              "@media screen and (min-width:100px){a{b:c}}");
    EXPECT_EQ(minify("@charset \"utf-8\"; a { b: c }"), "@charset \"utf-8\";a{b:c}");
}

TEST(CssMinify, ValueRewrites) {
    EXPECT_EQ(minify("a { margin: 0px 0.5em 0% 10px; padding: -0.25em }"), "a{margin:0 .5em 0 10px;padding:-.25em}");
    // not inside a function, not in a custom property (its value as it is,
    // but for the white space at its ends, which the standard trims), not
    // flex's 0px, not a percentage of a property that is no length's, not in
    // @property
    EXPECT_EQ(minify("a { width: calc(0px + 1em); --x:  0px  0.5 ; flex: 1 1 0px; flex-basis: 0%; opacity: 0% }"),
              "a{width:calc(0px + 1em);--x:0px  0.5;flex:1 1 0px;flex-basis:0%;opacity:0%}");
    EXPECT_EQ(minify("@property --l { syntax: '<length>'; initial-value: 0px }"),
              "@property --l{syntax:'<length>';initial-value:0px}");
    // colours: the shorter hex, a name where shorter, a name as hex in a colour's property
    EXPECT_EQ(minify("a { color: #AABBCC; b: #ff0000; c: #aabbccdd; d: #d2b48c; e: #abcdef }"),
              "a{color:#abc;b:red;c:#abcd;d:tan;e:#abcdef}");
    EXPECT_EQ(minify("a { color: white; background-color: WhiteSmoke; animation-name: white }"),
              "a{color:#fff;background-color:#f5f5f5;animation-name:white}");
    // a hash in a selector is an id
    EXPECT_EQ(minify("#ff0000 { x: y }"), "#ff0000{x:y}");
    EXPECT_EQ(minify("a { b: url( \"x.png\" ) }"), "a{b:url(\"x.png\")}");
}

// What minify writes means what the sheet meant (CSS Syntax 3 for the
// tokens, CSS Values 4 for the zero lengths):
// - a number is read whatever the C locale: under de_DE strtod read 0.5 as
//   0 (its decimal mark is a comma), and 0.5px became 0;
// - a token rewritten is kept apart from its neighbour where the source's
//   was: 0px.5px is two dimensions (0 then .5px), written 0.5px it is one;
//   #f00( is a hash then a parenthesis, written red( a function;
// - 0% is 0 for margins and padding only: a width's, a height's or an
//   inset's percentage of an indefinite size behaves as auto;
// - 0px is 0 only where the property takes lengths: z-index:0px and
//   opacity:0px are invalid (the declaration dropped) and 0 valid,
//   line-height's 0 a factor, -webkit-flex's 0 a grow factor
TEST(CssMinify, TheMeaningIsKept) {
    {
        const char* old = std::setlocale(LC_NUMERIC, nullptr);
        std::string saved = old ? old : "C";
        if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") || std::setlocale(LC_NUMERIC, "de_DE")) {
            std::string got = minify("a{margin:0.5px;width:0.9em}");
            double number = first("0.5px").number;
            std::setlocale(LC_NUMERIC, saved.c_str());
            EXPECT_EQ(got, "a{margin:.5px;width:.9em}");
            EXPECT_EQ(number, 0.5);
        } else {
            std::printf("[ note ] no de_DE locale on this system: the locale case is not run\n");
        }
    }
    EXPECT_EQ(minify("a{margin:0px.5px}"), "a{margin:0/**/.5px}");
    EXPECT_EQ(minify("a{color:#f00(x)}"), "a{color:red/**/(x)}");
    EXPECT_EQ(minify("a{width:0%;height:0%;max-width:0%;top:0%;inset:0%;margin:0%;padding-left:0%}"),
              "a{width:0%;height:0%;max-width:0%;top:0%;inset:0%;margin:0;padding-left:0}");
    EXPECT_EQ(minify("a{z-index:0px;opacity:0px;-webkit-flex:1 0px;line-height:0px;margin:0px;border-width:0em}"),
              "a{z-index:0px;opacity:0px;-webkit-flex:1 0px;line-height:0px;margin:0;border-width:0}");
    // and what it writes, written again, is the same
    for (const char* s : {"a{margin:0px.5px}", "a{color:#f00(x)}"}) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
    }
}

TEST(CssMinify, NamedColoursAreWebKitsColours) {
    // minify writes a colour's name as its shortest hex (or a shorter name);
    // its table is the one WebKit reads (tools/css_colors_oracle.py)
    for (const auto& c : oracle::CssNamedColors) {
        std::string got = minify(("a{color:" + std::string(c.name) + "}").c_str());
        std::string value = got.substr(8, got.size() - 9);
        char hex[8];
        std::snprintf(hex, sizeof hex, "#%06x", c.rgb);
        std::string want = hex;
        if (want[1] == want[2] && want[3] == want[4] && want[5] == want[6]) {
            want = std::string("#") + want[1] + want[3] + want[5];
        }
        if (value[0] == '#') {
            EXPECT_EQ(value, want) << c.name;
        } else {
            // a name kept or chosen: shorter than the hex, and of the same colour
            EXPECT_LT(value.size(), want.size() + (value == c.name ? 100 : 0)) << c.name;
        }
    }
}

TEST(CssMinify, IdempotentAndTheSameRules) {
    const char* sheets[] = {
        "a{b:c}",
        "@media (x:1){.a .b>c{d:0.5px !important;e:#FFFFFF}}@font-face{f:g}",
        "a { b: \"str\\\"ing\"; c: url(x y) }",
        ".n { &:hover { x: y } q: r }",
    };
    for (const char* s : sheets) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
        auto a = txt::css_stylesheet::parse(string(s));
        auto b = txt::css_stylesheet::parse(once);
        ASSERT_EQ(a.rules().size(), b.rules().size()) << s;
        for (size_t k = 0; k < a.rules().size(); ++k) {
            EXPECT_EQ(a.rules()[k].kind, b.rules()[k].kind);
            EXPECT_EQ(a.rules()[k].name, b.rules()[k].name);
            ASSERT_EQ(a.rules()[k].declarations.size(), b.rules()[k].declarations.size());
            for (size_t d = 0; d < a.rules()[k].declarations.size(); ++d) {
                EXPECT_EQ(a.rules()[k].declarations[d].name, b.rules()[k].declarations[d].name);
                EXPECT_EQ(a.rules()[k].declarations[d].important, b.rules()[k].declarations[d].important);
            }
        }
    }
    EXPECT_EQ(minify(""), "");
}

// A hex escape ends at its sixth digit, at a byte that is no hex digit, or
// with one white space of its own (CSS Syntax 3, 4.3.7, from memory). A name
// the source ended with a comment (`\e/**/ x`) has none: a space written
// after it would be the escape's, and the next token would run on into the
// name (`\e x` is one ident). Where minify writes white space after such a
// token it writes two spaces, the first the escape's (DESIGN 660); the
// expected outputs by hand
TEST(CssMinify, ASpaceAfterAnOpenHexEscapeIsTwo) {
    EXPECT_EQ(minify("a{b:\\e/**/ x}"), "a{b:\\e  x}");
    EXPECT_EQ(minify("p \\e/**/ x{}"), "p \\e  x{}");
    EXPECT_EQ(minify("a{b:x\\e/**/ -->}"), "a{b:x\\e  -->}");
    EXPECT_EQ(minify("a{b:\\e/**/ (x)}"), "a{b:\\e  (x)}");
    EXPECT_EQ(minify("@m \\e/**/ -->>L;"), "@m \\e  -->>L;");
    EXPECT_EQ(minify("a{b:#\\00000A/**/ 1px}"), "a{b:#\\00000A  1px}");
    // not open: the escape's own white space kept as one, seven digits (the
    // seventh is the name's), an escaped backslash; and open, but no white
    // space after it
    EXPECT_EQ(minify("a{b:\\e  x}"), "a{b:\\e  x}");
    EXPECT_EQ(minify("a{b:\\abcdef0/**/ x}"), "a{b:\\abcdef0 x}");
    EXPECT_EQ(minify("a{b:x\\\\e/**/ y}"), "a{b:x\\\\e y}");
    EXPECT_EQ(minify("a{b:\\e,x}"), "a{b:\\e,x}");
    for (const char* s : {"a{b:\\e/**/ x}", "p \\e/**/ x{}", "a{b:x\\e/**/ -->}", "@m \\e/**/ -->>L;"}) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
    }
}

// A licence comment between the rules is kept once, before them. Between the
// rules means at the top level as the parser nests its blocks, ( [ { and
// functions: in `{--:[}{{}}/*!` the [ stays open, the } after it closes
// nothing, and the comment lies in the custom property's value, kept there.
// It was taken to the top as well, a copy more at every run (FIX 3); the
// expected outputs by hand
TEST(CssMinify, ALicenceCommentIsKeptOnce) {
    EXPECT_EQ(minify("{--:[}{{}}/*!"), "{--:[}{{}}/*!*/]}");
    EXPECT_EQ(minify("a{--x:(}/*! l */)}b{c:d}"), "a{--x:(}/*! l */)}b{c:d}");
    // between rules, the same as before: once, before them
    EXPECT_EQ(minify("a{b:c}/*! l */d{e:f}"), "/*! l */a{b:c}d{e:f}");
    EXPECT_EQ(minify("a{b:[c]}/*! l */"), "/*! l */a{b:[c]}");
    for (const char* s : {"{--:[}{{}}/*!", "{--:{}[}{\"\"\"\"}/*!", "a{--x:(}/*! l */)}b{c:d}"}) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
    }
}

// CSS Syntax 3, 3.2 (from memory): a sheet's encoding is taken from its first
// bytes only when they are exactly `@charset "`, a name without `"`, and `";`
// (within the first 1024 bytes). An @charset written otherwise declares
// nothing; minify writes the first @charset first and in its shortest form,
// which may declare: where the finished sheet begins with the declaration's
// bytes and the source did not, a second space follows the keyword
// (`@charset  "`), which no token's content holds, so that minifying never
// makes a declaration the source did not have (DESIGN 660). The later forms:
// a bad string ended by its line feed and a string that begins `";`, and an
// escaped quote, whose `";` lies inside the prelude (FIX 2)
TEST(CssMinify, MinifyingDeclaresNoEncoding) {
    EXPECT_EQ(minify("@charset \"iso-8859-2\" ;"), "@charset  \"iso-8859-2\";");
    EXPECT_EQ(minify("@charset  \"iso-8859-2\";a{b:c}"), "@charset  \"iso-8859-2\";a{b:c}");
    EXPECT_EQ(minify(" @charset \"iso-8859-2\";"), "@charset  \"iso-8859-2\";");
    EXPECT_EQ(minify("/* c */@charset \"iso-8859-2\";"), "@charset  \"iso-8859-2\";");
    EXPECT_EQ(minify("/**/@charset \"iso-8859-2\n\";a{b:c}"), "@charset  \"iso-8859-2\n\";a{b:c}\";");
    EXPECT_EQ(minify("/**/@charset\"\\\";"), "@charset  \"\\\";\";");
    EXPECT_EQ(minify("/**/@charset \"iso-8859-2\n\";\n{}"), "@charset  \"iso-8859-2\n\";\n{}");
    // by name (FIX 3): `iso-8859-2` LF `/**/` is no label (the Encoding standard trims ASCII white
    // space only), the comment goes and `iso-8859-2` LF is one; a name that stays the same after the
    // trim (CR LF written as LF) keeps its declaration
    EXPECT_EQ(minify("@charset \"iso-8859-2\n/**/\";a{b:c}"), "@charset  \"iso-8859-2\n\";a{b:c}\";");
    EXPECT_EQ(minify("@charset \"iso-8859-2\n/**/\";\n{}"), "@charset  \"iso-8859-2\n\";\n{}");
    EXPECT_EQ(minify("@charset \"iso-8859-2\r\n\";a{b:c}"), "@charset \"iso-8859-2\n\";a{b:c}\";");
    // the names compared ASCII case-insensitively on both sides (FIX 4): a declaration with a capital
    // letter in its name stays one
    EXPECT_EQ(minify("@charset \"UTF-8\";a{b:c}"), "@charset \"UTF-8\";a{b:c}");
    EXPECT_EQ(minify("@charset \"ISO-8859-2\";"), "@charset \"ISO-8859-2\";");
    EXPECT_EQ(minify("@charset \"Shift_JIS\"; a { b : c }"), "@charset \"Shift_JIS\";a{b:c}");
    // a declaration stays one; a form that is none in any case stays as it is
    EXPECT_EQ(minify("@charset \"iso-8859-2\"; a { b : c }"), "@charset \"iso-8859-2\";a{b:c}");
    EXPECT_EQ(minify("@charset 'iso-8859-2' ;"), "@charset 'iso-8859-2';");
    for (const char* s : {"@charset \"iso-8859-2\" ;", " @charset \"x\";", "@charset \"x\";",
                          "/**/@charset \"iso-8859-2\n\";a{b:c}", "/**/@charset\"\\\";",
                          "/**/@charset \"iso-8859-2\n\";\n{}", "@charset \"iso-8859-2\n/**/\";a{b:c}",
                          "@charset \"iso-8859-2\n/**/\";\n{}", "@charset \"iso-8859-2\r\n\";a{b:c}"}) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
    }
}

// CSS Syntax 3, 9 (Serialization): the pairs of tokens that read as
// something else written one after the other, where a serializer puts a
// comment between them. The table, from memory (the text is not on disk):
//   ident:            ident, function, url, bad-url, -, number, percentage, dimension, CDC, (
//   at-keyword, hash, dimension:
//                     ident, function, url, bad-url, -, number, percentage, dimension, CDC
//   # and - (delims): ident, function, url, bad-url, -, number, percentage, dimension
//   number:           ident, function, url, bad-url, number, percentage, dimension, %
//   @ (delim):        ident, function, url, bad-url, -
//   . and + (delims): number, percentage, dimension
//   / (delim):        *
// The test takes every first token of the table against every second one,
// all 132 (a pair the table does not name must stay apart as well, and a
// mistake of memory leaves no named pair out), parted in the source by a
// comment and by white space, in each place minify writes tokens: a
// declaration's value, a selector, an at-rule's prelude and the block of an
// at-rule of no known grammar. What minify writes must read as the same
// tokens, white space and comments aside: the expected tokens are the
// pair's own, as listed here, between the place's tokens
TEST(CssMinify, TheSerializationPairsStayApart) {
    struct Piece {
        const char* text;
        std::vector<Tok> tokens;
    };
    const Piece firsts[] = {
        {"x", {{K::ident, "x"}}},
        {"@x", {{K::at_keyword, "@x"}}},
        {"#x", {{K::hash, "#x"}}},
        {"1px", {{K::dimension, "1px"}}},
        {"#", {{K::delim, "#"}}},
        {"-", {{K::delim, "-"}}},
        {"1", {{K::number, "1"}}},
        {"@", {{K::delim, "@"}}},
        {".", {{K::delim, "."}}},
        {"+", {{K::delim, "+"}}},
        {"/", {{K::delim, "/"}}},
    };
    const Piece seconds[] = {
        {"y", {{K::ident, "y"}}},
        {"f()", {{K::function, "f("}, {K::close_paren, ")"}}},
        {"url(u)", {{K::url, "url(u)"}}},
        {"url(u u)", {{K::bad_url, "url(u u)"}}},
        {"-", {{K::delim, "-"}}},
        {"2", {{K::number, "2"}}},
        {"2%", {{K::percentage, "2%"}}},
        {"2px", {{K::dimension, "2px"}}},
        {"-->", {{K::cdc, "-->"}}},
        {"()", {{K::open_paren, "("}, {K::close_paren, ")"}}},
        {"*", {{K::delim, "*"}}},
        {"%", {{K::delim, "%"}}},
    };
    struct Place {
        const char* before;
        const char* after;
        std::vector<Tok> head;
        std::vector<Tok> tail;
    };
    const Place places[] = {
        {"a{b:", "}", {{K::ident, "a"}, {K::open_curly, "{"}, {K::ident, "b"}, {K::colon, ":"}}, {{K::close_curly, "}"}}},
        {"p ", "{}", {{K::ident, "p"}}, {{K::open_curly, "{"}, {K::close_curly, "}"}}},
        {"@m ", ";", {{K::at_keyword, "@m"}}, {{K::semicolon, ";"}}},
        {"@m{", "}", {{K::at_keyword, "@m"}, {K::open_curly, "{"}}, {{K::close_curly, "}"}}},
    };
    auto read = [](const std::string& s) {
        std::vector<Tok> out;
        for (auto& t : tokens(s.c_str())) {
            if (t.kind != K::whitespace && t.kind != K::comment) {
                out.push_back(t);
            }
        }
        return out;
    };
    size_t cases = 0;
    for (const auto& place : places) {
        for (const auto& a : firsts) {
            for (const auto& b : seconds) {
                for (const char* between : {"/**/", " "}) {
                    std::string source = std::string(place.before) + a.text + between + b.text + place.after;
                    std::vector<Tok> want = place.head;
                    want.insert(want.end(), a.tokens.begin(), a.tokens.end());
                    want.insert(want.end(), b.tokens.begin(), b.tokens.end());
                    want.insert(want.end(), place.tail.begin(), place.tail.end());
                    // the source reads as the pieces say
                    std::vector<Tok> in = read(source);
                    ASSERT_EQ(in.size(), want.size()) << source;
                    std::string got = minify(source.c_str());
                    std::vector<Tok> out = read(got);
                    ASSERT_EQ(out.size(), want.size()) << source << " -> " << got;
                    for (size_t k = 0; k < want.size(); ++k) {
                        EXPECT_EQ(in[k].kind, want[k].kind) << source;
                        EXPECT_EQ(in[k].text, want[k].text) << source;
                        EXPECT_EQ(out[k].kind, want[k].kind) << source << " -> " << got;
                        EXPECT_EQ(out[k].text, want[k].text) << source << " -> " << got;
                    }
                    ++cases;
                }
            }
        }
    }
    EXPECT_EQ(cases, 4u * 11 * 12 * 2);
}

// What a sheet in an HTML <style> must not hold: </style ends the element
// (HTML, the raw text state, any case), <!-- and --> are the markers of
// HTML's comments and script escapes, and <!-- is CSS's CDO token, which <,
// ! and -- written together become. Taking out the white space or a
// comment between tokens must not make one of them (DESIGN 660); where the
// source had white space there a space parts them, else a comment. A
// sequence of the source inside a token stays, and a CDO or CDC between
// rules goes as before. The expected outputs by hand: the source's tokens
// with the white space the grammar needs, and a space or a comment where
// the sequence would cross
TEST(CssMinify, NoHtmlMarkerAcrossTokens) {
    // the fuzz harness's input (8 bytes): the value's tokens were <, !, --;
    // written <!-- they were a CDO
    EXPECT_EQ(minify("{h:< !--"), "{h:< !--}");
    EXPECT_EQ(minify("a{b:<!/**/--}"), "a{b:<!/**/--}");
    EXPECT_EQ(minify("a{b:</**/!--}"), "a{b:<!/**/--}");
    EXPECT_EQ(minify("p <!/**/--{}"), "p <!/**/--{}");
    EXPECT_EQ(minify("@m{<!/**/--}"), "@m{<!/**/--}");
    // -->: an ident ending in -- before >
    EXPECT_EQ(minify("a-- > b{x:y}"), "a-- >b{x:y}");
    EXPECT_EQ(minify("a--/**/>b{x:y}"), "a--/**/>b{x:y}");
    EXPECT_EQ(minify("a{b:x--/**/>}"), "a{b:x--/**/>}");
    // </style, in any case, also after an escaped <
    EXPECT_EQ(minify("a{b:< /style}"), "a{b:< /style}");
    EXPECT_EQ(minify("a{b:</ STYLE}"), "a{b:</ STYLE}");
    EXPECT_EQ(minify("a{b:<//**/Style}"), "a{b:<//**/Style}");
    EXPECT_EQ(minify("a{b:x\\< /stYle}"), "a{b:x\\< /stYle}");
    EXPECT_EQ(minify("a{b:< /styles}"), "a{b:< /styles}");
    // not a marker: a space is left out as before
    EXPECT_EQ(minify("a{b:< /stylo}"), "a{b:</stylo}");
    EXPECT_EQ(minify("a{b:< !-x}"), "a{b:<!-x}");
    // inside a token, the source's; CDO and CDC between rules dropped
    EXPECT_EQ(minify("a{content:\"</style><!---->\"}"), "a{content:\"</style><!---->\"}");
    EXPECT_EQ(minify("<!-- a{b:c} -->"), "a{b:c}");
    // and written again, the same
    for (const char* s : {"{h:< !--", "a{b:</**/!--}", "a-- > b{x:y}", "a{b:< /style}", "a{b:<//**/Style}"}) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
    }
}

// A first @charset with a block (no @charset: CSS Syntax 3 reads the bytes
// `@charset "…";` alone as one, and any other form as an at-rule of no
// grammar) keeps its block as any other at-rule does: it was written as the
// statement `@charset …;`, its block gone (found by the fuzz harness once it
// compared the blocks' tokens, DESIGN 660); the licences go before it
TEST(CssMinify, AFirstCharsetWithABlockKeepsIt) {
    EXPECT_EQ(minify("@charset \"x\" { a  b }"), "@charset \"x\"{a b}");
    EXPECT_EQ(minify("/*! l */ @charset \"x\" { a } p{q:r}"), "/*! l */@charset \"x\"{a}p{q:r}");
    // (not at the first bytes, the source's @charset declared no encoding: written first,
    // it keeps a second space after the keyword, see MinifyingDeclaresNoEncoding)
    EXPECT_EQ(minify("/*! l */ @charset \"x\"; p{q:r}"), "@charset  \"x\";/*! l */p{q:r}");
    for (const char* s : {"@charset \"x\" { a  b }", "/*! l */ @charset \"x\" { a } p{q:r}"}) {
        string once = txt::minify_css(string(s));
        EXPECT_EQ(txt::minify_css(once), once) << s;
    }
}

//------------------------------------------------------------------------
// css_selector's specificity (Selectors 4, 17)
//------------------------------------------------------------------------
TEST(CssSelectorSpecificity, Counts) {
    auto spec = [](const char* s, size_t i = 0) { return txt::css_selector(string(s)).specificity(i); };
    EXPECT_EQ(spec("*"), 0u);
    EXPECT_EQ(spec("li"), 0x000001u);
    EXPECT_EQ(spec("ul li"), 0x000002u);
    EXPECT_EQ(spec("ul ol+li"), 0x000003u);
    EXPECT_EQ(spec("h1 + *[rel=up]"), 0x000101u);
    EXPECT_EQ(spec("ul ol li.red"), 0x000103u);
    EXPECT_EQ(spec("li.red.level"), 0x000201u);
    EXPECT_EQ(spec("#x34y"), 0x010000u);
    EXPECT_EQ(spec("#s12:not(FOO)"), 0x010001u);
    EXPECT_EQ(spec(".foo :is(.bar, #baz)"), 0x010100u);
    EXPECT_EQ(spec(":where(#a) b"), 0x000001u);
    EXPECT_EQ(spec("li:nth-child(2n+1 of .x)"), 0x000201u);
    EXPECT_EQ(spec("a:hover"), 0x000101u);
    txt::css_selector list(string("a, #b, .c"));
    EXPECT_EQ(list.size(), 3u);
    EXPECT_EQ(list.specificity(1), 0x010000u);
    EXPECT_EQ(list.specificity(3), 0u);
    auto doc = txt::html_document::parse(string("<p class=c id=b>x</p>"));
    auto p = doc.select_first(string("p"));
    EXPECT_FALSE(list.matches(p, 0));
    EXPECT_TRUE(list.matches(p, 1));
    EXPECT_TRUE(list.matches(p, 2));
    EXPECT_FALSE(list.matches(p, 3));
}

//------------------------------------------------------------------------
// inline_css (CSS Cascade 4, one origin)
//------------------------------------------------------------------------
TEST(CssInline, TheCascade) {
    const char* page = "<p class=x id=y>a</p>";
    // the more specific wins, then the later
    EXPECT_EQ(inlined(page, "#y { color: red } .x { color: blue } p { color: green }"),
              "<html><head></head><body><p class=\"x\" id=\"y\" style=\"color: red;\">a</p></body></html>");
    EXPECT_EQ(inlined(page, ".x { color: blue } .x { color: green }"),
              "<html><head></head><body><p class=\"x\" id=\"y\" style=\"color: green;\">a</p></body></html>");
    // !important over specificity
    EXPECT_EQ(inlined(page, "#y { color: red } p { color: green !important }"),
              "<html><head></head><body><p class=\"x\" id=\"y\" style=\"color: green !important;\">a</p></body></html>");
    // the element's own style over the sheet but for its !important
    EXPECT_EQ(inlined("<p style=\"color: black\">a</p>", "p { color: red; margin: 0 }"),
              "<html><head></head><body><p style=\"margin: 0; color: black;\">a</p></body></html>");
    EXPECT_EQ(inlined("<p style=\"color: black\">a</p>", "p { color: red !important }"),
              "<html><head></head><body><p style=\"color: red !important;\">a</p></body></html>");
    EXPECT_EQ(inlined("<p style=\"color: black !important\">a</p>", "p { color: red !important }"),
              "<html><head></head><body><p style=\"color: black !important;\">a</p></body></html>");
    // a shorthand of less precedence before a longhand of more
    EXPECT_EQ(inlined("<p class=x>a</p>", ".x { margin-top: 5px } p { margin: 0 }"),
              "<html><head></head><body><p class=\"x\" style=\"margin: 0; margin-top: 5px;\">a</p></body></html>");
}

TEST(CssInline, WhatAStyleAttributeCannotHold) {
    std::string got = inlined("<a href=x>a</a>", "a:hover { color: red } a { color: blue } @media print { a { x: y } } "
                                                 "a::before { content: 'x' }");
    EXPECT_EQ(got, "<html><head><style>a:hover{color:red;}@media print{a{x:y;}}a::before{content:'x';}</style></head>"
                   "<body><a href=\"x\" style=\"color: blue;\">a</a></body></html>");
    EXPECT_EQ(inlined("<a href=x>a</a>", "a:hover, a { color: red }"),
              "<html><head><style>a:hover{color:red;}</style></head><body><a href=\"x\" style=\"color: red;\">a</a>"
              "</body></html>");
    EXPECT_EQ(inlined("<a href=x>a</a>", "a:hover { color: red }", {.keep_style_elements = false}),
              "<html><head></head><body><a href=\"x\">a</a></body></html>");
}

// What a user or a browser decides (Selectors 4: :invalid, :checked's
// :indeterminate, :placeholder-shown, ...) is read by the selector as
// matching nothing; such a selector stays in the <style> wherever the
// pseudo-class stands: inlined, :not(:invalid) would match every element
// and :invalid none, the rule lost. Derived from Selectors 4: a document
// read from text has no user state
TEST(CssInline, UserStatesStayInTheStyle) {
    EXPECT_EQ(inlined("<input>", "input:invalid { color: red }"),
              "<html><head><style>input:invalid{color:red;}</style></head><body><input></body></html>");
    EXPECT_EQ(inlined("<p class=a>x</p><p class=a>y</p>", ".a:not(:invalid) { border: 0 }"),
              "<html><head><style>.a:not(:invalid){border:0;}</style></head><body><p class=\"a\">x</p>"
              "<p class=\"a\">y</p></body></html>");
    EXPECT_EQ(inlined("<input>", "input:PLACEHOLDER-shown, input { color: red }"),
              "<html><head><style>input:PLACEHOLDER-shown{color:red;}</style></head><body>"
              "<input style=\"color: red;\"></body></html>");
}

// A <style> of the page for other media (HTML: the media attribute, a media
// query list; empty, all and screen are every screen) is left where it is:
// a style attribute would apply it on every screen
TEST(CssInline, AStyleOfOtherMediaIsLeftAlone) {
    EXPECT_EQ(inlined("<html><head><style media=print>.a{display:none}</style></head><body><p class=a>x</p></body></html>"),
              "<html><head><style media=\"print\">.a{display:none}</style></head><body><p class=\"a\">x</p></body></html>");
    EXPECT_EQ(inlined("<style media=\"screen and (max-width: 600px)\">p{x:y}</style><p>x</p>"),
              "<html><head><style media=\"screen and (max-width: 600px)\">p{x:y}</style></head><body><p>x</p></body>"
              "</html>");
    EXPECT_EQ(inlined("<style media=\" ALL \">p{x:y}</style><style media=screen>p{z:w}</style><style media>p{v:u}</style>"
                      "<p>x</p>"),
              "<html><head></head><body><p style=\"x: y; z: w; v: u;\">x</p></body></html>");
}

TEST(CssInline, ThePagesOwnStyles) {
    std::string page = "<html><head><style>p { color: red }</style><style type=text/x>keep</style></head>"
                       "<body><p class=k>a</p></body></html>";
    EXPECT_EQ(inlined(page.c_str()),
              "<html><head><style type=\"text/x\">keep</style></head><body><p class=\"k\" style=\"color: red;\">a</p>"
              "</body></html>");
    // a sheet given: the page's <style> kept as it is
    EXPECT_EQ(inlined(page.c_str(), "p { margin: 0 }", {.remove_classes = true}),
              "<html><head><style>p { color: red }</style><style type=\"text/x\">keep</style></head>"
              "<body><p style=\"margin: 0;\">a</p></body></html>");
}

// The <style> of the rules that stay is raw text to the HTML parser, ended
// by the first </style in any case: a "</" of the sheet (here in a string,
// where CSS reads \/ as /) is written <\/, so a sheet cannot close the
// element and open a script. The page written is read back by the HTML
// parser (the standard's tokenizer, html_document): one style element,
// holding the whole rule, and no script
TEST(CssInline, AStylesheetCannotCloseItsStyleElement) {
    const char* css = ".a::after{content:\"</style><script>alert(1)</script>\"} .b::before{content:'</STYLE >'}";
    std::string got = inlined("<p class=a>x</p>", css);
    EXPECT_EQ(got, "<html><head><style>.a::after{content:\"<\\/style><script>alert(1)<\\/script>\";}"
                   ".b::before{content:'<\\/STYLE >';}</style></head><body><p class=\"a\">x</p></body></html>");
    auto doc = txt::html_document::parse(string(got));
    EXPECT_TRUE(doc.select(string("script")).empty());
    auto styles = doc.select(string("style"));
    ASSERT_EQ(styles.size(), 1u);
    EXPECT_NE(styles[0].text().as_string_view().find("alert(1)"), std::string_view::npos);
    // and the rule read back is the rule: the escape is CSS's own
    auto back = txt::css_stylesheet::parse(styles[0].text());
    ASSERT_EQ(back.rules().size(), 2u);
    auto value = txt::css_tokens(back.rules()[0].declarations[0].value).value();
    ASSERT_EQ(value.size(), 1u);
    EXPECT_EQ(value[0].kind, txt::css_token_kind::string);
}

// remove_classes drops a class once no rule left in a <style> uses it: a
// rule kept (here :hover) or a page's <style> not inlined (media=print)
// still selects by it, so it stays; the others go
TEST(CssInline, RemovedClassesAreOnlyThoseNoRuleLeftUses) {
    EXPECT_EQ(inlined("<p class=\"k a\">x</p>", "p.k { color: red } .a:hover { color: blue }", {.remove_classes = true}),
              "<html><head><style>.a:hover{color:blue;}</style></head><body><p class=\"a\" style=\"color: red;\">x</p>"
              "</body></html>");
    EXPECT_EQ(inlined("<style>.k{color:red}</style><style media=print>.p{display:none}</style><p class=\"k p\">x</p>",
                      "", {.remove_classes = true}),
              "<html><head><style media=\"print\">.p{display:none}</style></head><body><p class=\"p\" "
              "style=\"color: red;\">x</p></body></html>");
    EXPECT_EQ(inlined("<p class=k>x</p>", "p.k { color: red }", {.remove_classes = true}),
              "<html><head></head><body><p style=\"color: red;\">x</p></body></html>");
}

// A style attribute is a list of declarations (CSS Style Attributes): a }
// at its top level is part of the declaration it stands in, which is then
// invalid and dropped, and the declarations after it stand. Read as a
// rule's block it ended the block: "color: red}x" was taken as color: red
// and "margin: 0" lost
TEST(CssInline, AStyleAttributesBraceSpoilsOnlyItsDeclaration) {
    EXPECT_EQ(inlined("<p style=\"color: red}x; margin: 0\">a</p>", "p { padding: 0 }"),
              "<html><head></head><body><p style=\"padding: 0; margin: 0;\">a</p></body></html>");
    EXPECT_EQ(inlined("<p style=\"color: blue; content: '}'\">a</p>", "p { padding: 0 }"),
              "<html><head></head><body><p style=\"padding: 0; color: blue; content: '}';\">a</p></body></html>");
}

TEST(CssInline, PastTheBoundTheRulesStay) {
    std::string css;
    for (int i = 0; i < 10001; ++i) {
        css += ".c" + std::to_string(i) + " { x: y }";
    }
    std::string got = inlined("<p class=c10000>a</p>", css.c_str());
    // the 10 001st rule is past the 10 000 inlined: kept in the <style>
    EXPECT_NE(got.find("<style>.c10000{x:y;}</style>"), std::string::npos);
    EXPECT_NE(got.find("<p class=\"c10000\">a</p>"), std::string::npos);
}

// The matching's work is bounded by the input: 64 a byte of the page and
// the sheet (and 2^20): the elements visited, their attributes, the
// matcher's steps and the attribute bytes it reads. Fifty
// div:has(div div span) over n nested divs walk each div's subtree for
// each div, n^2 a selector (227 ms a selector at 8 000); counted here
// (instructions, linearity.h): past the bound the rules stay in the
// <style>, so the work is linear in n
TEST(CssInline, MatchingWorkIsBoundedByTheInput) {
    auto gen = [](size_t n) {
        std::string page;
        for (size_t k = 0; k < n; ++k) {
            page += "<div>";
        }
        return string(page);
    };
    std::string css;
    for (int i = 0; i < 50; ++i) {
        css += "div:has(div div span) { a" + std::to_string(i) + ": b }";
    }
    const string sheet(css);
    EXPECT_LINEAR(gen, [&](const string& page) { return txt::inline_css(page, sheet).size(); },
                  linearity::Options{.n = 1000, .max_n = size_t(1) << 15, .repeats = 3});
    // past the bound the rules stay where they were
    std::string got(txt::inline_css(gen(8000), sheet).as_string_view());
    EXPECT_NE(got.find("div:has(div div span){a49:b;}</style>"), std::string::npos);
    EXPECT_EQ(got.find("style=\""), std::string::npos) << got.substr(0, 300);
}

// The declarations given to the elements — each its record (40 bytes) and
// its text, which the style attributes are written from — are bounded by
// the input: 32 bytes a byte of the page and the sheet (and 1 MiB). n <p>
// and a rule "p,p,…,p{a:b}" of n selectors give n^2 declarations (1 000
// and 8 KB were 213 MB); past the bound the selectors stay in the <style>.
// A unit is a <p></p> and a ",p", 9 bytes: at most 288 bytes given a unit,
// held in each element's vector doubled as it grows (allocated: up to 2.4
// times what is held over the doublings, 13 records an element here: 690
// bytes; peak: the vector and its last growth, 2x: 576), beside what does
// not depend on the bound: the element's place in the inlining's index by
// node number (a slot of 4 bytes, up to 8 with the vector's growth, and its
// record: its node, its records' vector, its style, 64 bytes, up to 128),
// the winner of each property while its style is made, its style's text
// (about 250 bytes in all), the sheet's tokens and the selector's compile
// for the ",p" (about 200 allocated), the page parsed and written (about
// 100). Bounds: peak 1 280 (576 + 250 + 200 + 100, and a fifth more),
// allocated 3 072 (690 x 2 for the vector and the records copied into the
// winners, 250, 200, 100, a fifth more). Measured before DESIGN 658, with
// hash maps by node number in place of the index (Release, unmanaged): peak
// 954, 2 519 allocated a unit
TEST(CssInline, DeclarationsGivenAreBoundedByTheInput) {
    auto gen = [](size_t n) {
        std::string page, css = "p";
        for (size_t k = 0; k < n; ++k) {
            page += "<p></p>";
            css += ",p";
        }
        css += "{a:b}";
        return std::pair<string, string>(string(page), string(css));
    };
    auto f = [](const std::pair<string, string>& in) { return txt::inline_css(in.first, in.second); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 1280,
                                                           .allocated_per_unit = 3072,
                                                           .which = memory_linearity::memory::unmanaged});
    std::string got(f(gen(1000)).as_string_view());
    EXPECT_NE(got.find("<style>p"), std::string::npos);
    EXPECT_NE(got.find("<p style=\"a: b;\"></p>"), std::string::npos);
}

// module review txt, finding 3 (DESIGN 1013): the sheet was parsed within
// the default 2^22 tokens after the page's <style> elements were marked
// dropped, so a rule past them was neither inlined nor kept (a 9 MiB sheet
// lost every rule past the limit). Read whole now, as minify_css reads it:
// 2^22 comments (one token each) and then the rule, in the sheet given and
// in the page's own <style>
TEST(CssInline, ASheetPastTheTokenLimitIsReadWhole) {
    std::string comments;
    comments.reserve(4 * (size_t(1) << 22));
    for (size_t k = 0; k < (size_t(1) << 22); ++k) {
        comments += "/**/";
    }
    const std::string want = "<p class=\"z\" style=\"color: red;\">x</p>";
    std::string given(txt::inline_css(string("<p class=z>x</p>"), string(comments + ".z{color:red}")).as_string_view());
    EXPECT_NE(given.find(want), std::string::npos) << given.substr(0, 200);
    std::string own(txt::inline_css(string("<style>" + comments + ".z{color:red}</style><p class=z>x</p>"), string_view())
                        .as_string_view());
    EXPECT_NE(own.find(want), std::string::npos) << own.substr(0, 200);
    // the <style> was read whole and is dropped: nothing of it is left
    EXPECT_EQ(own.find("<style>"), std::string::npos);
}

//------------------------------------------------------------------------
// Memory
//------------------------------------------------------------------------
// A sheet of rules of 46 bytes. Managed, what the sheet keeps: a rule's
// record and strings (its prelude, a declaration's name and value), seven
// allocations a rule, 458 bytes measured. Plain, while the sheet is read:
// the tokens of the text (32 bytes each, 18 a rule) in a room doubled as it
// grows, the old room and the new one together at a growth (1573 bytes a
// rule measured alone). A plain byte is a byte of malloc's block: in the
// whole program, after other tests, macOS gives the room's largest asks
// (8 and 16 MiB) blocks larger by up to 6.7 MB, the same allocations
// otherwise (2131 bytes a rule measured): the plain bound leaves room for
// it, each kind is held to its own. Managed: Debug counts it
// A fault kept by the sheet is its offset and a pointer to the reading's
// own sentence, 16 bytes: a{!;!;…} is a fault every 2 bytes (each "!" an
// invalid declaration). The faults' vector doubles as it grows, so all its
// rooms together are under twice what it holds: 32 bytes a fault, and a
// fifth more for the rest of the sheet's managed growth (its one rule):
// 40. A fault was a copy of its sentence too, about 106 bytes. Managed:
// Debug counts it
// inline_css over a sheet of n rules ".k{b:1px}" and a line feed, 10
// bytes, which match nothing on a page of one <p>: the sheet read whole
// (no token limit, DESIGN 1013), its memory linear in the sheet. A rule is
// its tokens while the sheet is read (8 of 32 bytes in a room doubled: at a
// growth the old room beside the new, 768), its record and strings kept by
// the sheet (about 460 managed, CssStylesheet.BytesARule), and past the
// 10 000 rules inlined its text written to the <style> that stays (the rule
// written, its copy with every "</" escaped, the page around it: under 64).
// Plain and managed: Debug counts both
TEST(CssInline, BytesAByteOfTheSheet) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += ".k{b:1px}\n";
        }
        return string(s);
    };
    const string page("<p>x</p>");
    auto f = [&](const string& sheet) { return txt::inline_css(page, sheet); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 20000, .peak_per_unit = 1536, .allocated_per_unit = 3072});
}

TEST(CssStylesheet, BytesAFault) {
    auto gen = [](size_t n) {
        std::string s = "a{";
        for (size_t k = 0; k < n; ++k) {
            s += "!;";
        }
        return string(s + "}");
    };
    auto f = [](const string& s) { return txt::css_stylesheet::parse(s); };
    EXPECT_EQ(f(gen(3)).errors().size(), 3u);
    EXPECT_STREQ(f(gen(1)).errors()[0].message, f(gen(2)).errors()[1].message);
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 4000, .peak_per_unit = 40, .allocated_per_unit = 40,
                                                           .which = memory_linearity::memory::managed});
}

// The tokens of a text: ".k{b:1px}" and a line feed, 10 bytes, are 8
// tokens of 32 bytes: 256. Gathered in a room doubled as it grows (its
// capacity at most twice the tokens: 512; at a growth the old room beside
// the new: 768), then copied into the vector returned (256): a peak of 768
// at most, allocated at most the doublings (under twice the last room:
// 1 024) and the vector returned, 1 280. Measured (Debug): 655 peak, 786
// allocated. Managed and plain memory: Debug
TEST(CssTokens, BytesAByte) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += ".k{b:1px}\n";
        }
        return string(s);
    };
    auto f = [](const string& s) { return txt::css_tokens(s); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 768, .allocated_per_unit = 1280});
}

// A rule of 50 bytes, 22 tokens: the parse's tokens (32 bytes each in a
// room doubled: at a growth the old room and the new, 3 x 704 = 2 112) and
// the rule kept (its record and strings: about 460, CssStylesheet.
// BytesARule): the peak is the parse's, at most about 2 570, bounded at
// 2 600. Allocated: the tokens' doublings (under 4 x 704), the rule, the
// tokens of the selector and each value read again to be written (22 in
// rooms doubled: 1 408), the written text and its closed copy (about 100):
// about 4 800, bounded at 5 760. Measured (Debug): 2 084 peak, 5 508
// allocated. Managed and plain memory: Debug
TEST(CssMinify, BytesAByte) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += ".k" + std::to_string(1000000 + k) + " { margin: 0px 0.5em; color: #FF0000 }\n";
        }
        return string(s);
    };
    auto f = [](const string& s) { return txt::minify_css(s); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 2600, .allocated_per_unit = 5760});
}

TEST(CssStylesheet, BytesARule) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t k = 0; k < n; ++k) {
            s += ".selector-" + std::to_string(1000000 + k) + " { color: red; margin: 0 }  ";
        }
        return string(s);
    };
    auto f = [](const string& s) { return txt::css_stylesheet::parse(s); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 640, .allocated_per_unit = 640,
                                                           .which = memory_linearity::memory::managed});
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 4000, .peak_per_unit = 3072,
                                                           .allocated_per_unit = 3584,
                                                           .which = memory_linearity::memory::unmanaged});
}
