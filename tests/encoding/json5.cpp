//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json::options' comments, trailing_commas and json5. JSON5 against
// JavaScript (tools/json5_oracle.ts writes json5_tests.h): three thousand
// texts of every construct, each the value the engine makes of it. JSONC:
// a strict text with comments put where white space may be reads as the
// text does, its errors at the same places; a trailing comma only before ']'
// and '}'. Then what JSON5 refuses and where, Infinity and NaN in a double
// field and not in a json value, the typed reads, the readers of a text and
// of a stream in pieces, the bound of a stream read whole, the task, and the
// strict defaults, which take none of it.
#include <tests/encoding/common.h>
#include <tests/encoding/json5_tests.h>

#include <cmath>
#include <string>
#include <vector>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    json::options json5() {
        json::options o;
        o.json5 = true;
        return o;
    }

    json::options jsonc() {
        json::options o;
        o.comments = true;
        o.trailing_commas = true;
        return o;
    }

    struct server {
        string host;
        int port = 0;
        double ratio = 0;
        double limit = 0;
        vector<string> tags;

        void describe(field_list& f) {
            f.add("host", host);
            f.add("port", port);
            f.add("ratio", ratio);
            f.add("limit", limit);
            f.add("tags", tags);
        }
    };

    // Every token of a reader, as text, until it ends or fails
    std::string tokens(json::reader& r) {
        std::string s;
        while (auto t = r.next()) {
            s += std::string(t->text().as_string_view());
            s += '|';
        }
        if (r.last_error()) {
            s += "!" + std::string(r.last_error()->message().as_string_view());
        }
        return s;
    }
}

TEST(Json5_Tests, AsJavaScriptReadsIt) {
    size_t n = 0;
    for (const auto& c : json5_oracle::reads) {
        auto v = json::parse(string(c.text), json5());
        ASSERT_TRUE(v) << c.text << ": " << v.error().message();
        auto want = json::parse(string(c.json));
        ASSERT_TRUE(want) << c.json;
        EXPECT_EQ(*v, *want) << c.text << "\n  JavaScript: " << c.json << "\n  here: " << v->to_string();
        // the reader of the text and of a stream in pieces read the same
        json::reader r(string(c.text), json5());
        auto w = r.read();
        ASSERT_TRUE(w) << c.text;
        EXPECT_EQ(*w, *v);
        sgcl::io::reader in(make_tracked<dribble>(std::string(c.text), 1 + n % 7));
        auto s = json::parse(in, json5());
        ASSERT_TRUE(s) << c.text;
        EXPECT_EQ(*s, *v);
        ++n;
    }
    EXPECT_EQ(n, 3000u);
}

TEST(Json5_Tests, TheSpecExample) {
    const char* text = R"({
  // comments
  unquoted: 'and you can quote me on that',
  singleQuotes: 'I can use "double quotes" here',
  lineBreaks: "Look, Mom! \
No \\n's!",
  hexadecimal: 0xdecaf,
  leadingDecimalPoint: .8675309, andTrailing: 8675309.,
  positiveSign: +1,
  trailingComma: 'in objects', andIn: ['arrays',],
  "backwardsCompatible": "with JSON",
})";
    auto v = json::parse(text, json5());
    ASSERT_TRUE(v) << v.error().message();
    EXPECT_EQ(v->to_string(), R"({"unquoted":"and you can quote me on that","singleQuotes":"I can use \"double quotes\" here","lineBreaks":"Look, Mom! No \\n's!","hexadecimal":912559,"leadingDecimalPoint":0.8675309,"andTrailing":8675309,"positiveSign":1,"trailingComma":"in objects","andIn":["arrays"],"backwardsCompatible":"with JSON"})");
}

TEST(Json5_Tests, RefusesWithThePlace) {
    struct Case {
        const char* text;
        errc code;
        uint32_t line;
        uint32_t column;
    };
    for (const Case& c : {Case{"[1, /* open", errc::unexpected_end, 1, 5}, Case{"['a\\1']", errc::invalid_escape, 1, 4},
                          Case{"['\\01']", errc::invalid_escape, 1, 3}, Case{"['\\x4']", errc::invalid_escape, 1, 3},
                          Case{"[0x]", errc::syntax, 1, 2}, Case{"[0x10000000000000000]", errc::out_of_range, 1, 2},
                          Case{"['a\nb']", errc::syntax, 1, 4}, Case{"[.]", errc::syntax, 1, 2}, Case{"['open", errc::unexpected_end, 1, 7},
                          // strict JSON's errors, at their places in the text as written
                          Case{"{a: 'x', b: [1, 2, x]}", errc::syntax, 1, 20}, Case{"{\n  'k': 0x10,\n  q: [1,,],\n}", errc::syntax, 3, 9},
                          Case{"[1,,]", errc::syntax, 1, 4}, Case{"{a: 1 b: 2}", errc::syntax, 1, 7}, Case{"[01]", errc::syntax, 1, 3},
                          Case{"{a: 1, a: 2}", errc::duplicate_key, 1, 8}, Case{"[+]", errc::syntax, 1, 2}, Case{"[NaX]", errc::syntax, 1, 2},
                          Case{"[Infinity]", errc::unsupported_value, 1, 2}, Case{"{n: -NaN}", errc::unsupported_value, 1, 5},
                          Case{"/* a */ 'x' 'y'", errc::syntax, 1, 13}}) {
        auto v = json::parse(c.text, json5());
        ASSERT_FALSE(v) << c.text;
        EXPECT_EQ(v.error().code(), c.code) << c.text << ": " << v.error().message();
        EXPECT_EQ(v.error().line(), c.line) << c.text << ": " << v.error().message();
        EXPECT_EQ(v.error().column(), c.column) << c.text << ": " << v.error().message();
        // the reader of a stream says the same
        sgcl::io::reader in(make_tracked<dribble>(std::string(c.text), 2));
        auto s = json::parse(in, json5());
        ASSERT_FALSE(s) << c.text;
        EXPECT_EQ(s.error().code(), c.code) << c.text;
        EXPECT_EQ(s.error().offset(), v.error().offset()) << c.text;
        EXPECT_EQ(s.error().line(), c.line) << c.text;
    }
    EXPECT_EQ(json::parse("[Infinity]", json5()).error().message(), "1:2: Infinity has no JSON value (a typed read into a double field takes it)");
}

TEST(Json5_Tests, InfinityAndNaNInADoubleField) {
    auto s = json::parse<server>("{host: 'h', limit: -Infinity, ratio: NaN, port: 0x50, tags: ['a',],}", json5());
    ASSERT_TRUE(s) << s.error().message();
    EXPECT_EQ(s->host, "h");
    EXPECT_EQ(s->port, 80);
    EXPECT_TRUE(std::isinf(s->limit) && s->limit < 0);
    EXPECT_TRUE(std::isnan(s->ratio));
    EXPECT_EQ(s->tags.size(), 1u);
    // a literal past a double's range is Infinity in JSON5, as in JavaScript
    auto big = json::parse<server>("{limit: 1e400}", json5());
    ASSERT_TRUE(big);
    EXPECT_TRUE(std::isinf(big->limit) && big->limit > 0);
    // not for an integer field, nor without json5
    EXPECT_EQ(json::parse<server>("{port: Infinity}", json5()).error().code(), errc::out_of_range);
    EXPECT_EQ(json::parse<server>(R"({"limit": 1e400})").error().code(), errc::out_of_range);
    // the typed errors at their places in the text
    auto e = json::parse<server>("{\n  host: 'h',\n  port: 'x',\n}", json5());
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), errc::type_mismatch);
    EXPECT_EQ(e.error().line(), 3u);
    EXPECT_EQ(e.error().column(), 9u);
    EXPECT_EQ(e.error().path(), "/port");
    // from a stream
    sgcl::io::reader in(make_tracked<dribble>(std::string("{host: 'x', limit: Infinity}"), 3));
    auto t = json::parse<server>(in, json5());
    ASSERT_TRUE(t) << t.error().message();
    EXPECT_TRUE(std::isinf(t->limit));
}

// Comments where strict JSON has white space: the same value, and the same
// errors at the same offsets, lines and columns as the text with the
// comments made spaces
TEST(Jsonc_Tests, CommentsAreWhiteSpace) {
    const char* texts[] = {
        R"({"a": [1, 2, {"b": null}], "c": "x"})", R"([true, false, "s\"t//r", "/*no*/"])", R"({"k": 1 "j": 2})",
        R"([1, 2, 3)", R"({"a": tru})", R"("\q")", R"([1, 2] 3)",
    };
    for (const char* t : texts) {
        std::string text(t), spaced(t), commented;
        // a comment of each kind after every structural character
        commented.clear();
        spaced.clear();
        bool in_string = false, escape = false;
        size_t k = 0;
        for (char c : text) {
            commented += c;
            spaced += c;
            if (in_string) {
                in_string = !(c == '"' && !escape);
                escape = !escape && c == '\\';
                continue;
            }
            in_string = c == '"';
            if (c == '[' || c == '{' || c == ',' || c == ':') {
                const std::string comment = k++ % 2 ? "/* x\n*/" : "// y\n";
                commented += comment;
                for (char d : comment) {
                    spaced += d == '\n' ? '\n' : ' ';
                }
            }
        }
        auto a = json::parse(string(commented), jsonc());
        auto b = json::parse(string(spaced));
        ASSERT_EQ(bool(a), bool(b)) << commented;
        if (a) {
            EXPECT_EQ(*a, *b);
        } else {
            EXPECT_EQ(a.error(), b.error()) << commented << ": " << a.error().message() << " / " << b.error().message();
        }
        // the reader of a stream in pieces
        for (size_t piece : {1, 3, 64}) {
            sgcl::io::reader in(make_tracked<dribble>(commented, piece));
            auto s = json::parse(in, jsonc());
            ASSERT_EQ(bool(s), bool(b)) << commented;
            if (!s) {
                EXPECT_EQ(s.error().code(), b.error().code());
                EXPECT_EQ(s.error().offset(), b.error().offset());
                EXPECT_EQ(s.error().line(), b.error().line());
                EXPECT_EQ(s.error().column(), b.error().column());
            }
        }
    }
}

TEST(Jsonc_Tests, EachOptionAlone) {
    json::options c;
    c.comments = true;
    json::options t;
    t.trailing_commas = true;
    EXPECT_TRUE(json::parse("[1, /* c */ 2] // end", c));
    EXPECT_FALSE(json::parse("[1, 2,]", c));
    EXPECT_TRUE(json::parse("[1, 2,]", t));
    EXPECT_TRUE(json::parse("{\"a\": 1,}", t));
    EXPECT_FALSE(json::parse("[1, 2] // end", t));
    // a comma before a comment before the end is trailing
    EXPECT_EQ(json::parse("[1, 2, /* c */\n]", jsonc())->to_string(), "[1,2]");
    // one trailing comma, not two, not alone
    EXPECT_FALSE(json::parse("[1,,]", jsonc()));
    EXPECT_FALSE(json::parse("[,]", jsonc()));
    EXPECT_FALSE(json::parse("{,}", jsonc()));
    EXPECT_EQ(json::parse("[,]", jsonc()).error().offset(), 1u);
    // a slash that starts no comment, an unclosed one
    EXPECT_EQ(json::parse("[1 / 2]", jsonc()).error().code(), errc::syntax);
    auto open = json::parse("[1,\n /* never", jsonc());
    ASSERT_FALSE(open);
    EXPECT_EQ(open.error().code(), errc::unexpected_end);
    EXPECT_EQ(open.error().line(), 2u);
    EXPECT_EQ(open.error().column(), 2u);
    EXPECT_EQ(open.error().message(), "2:2: a comment /* without its */");
    // a comment's characters inside a string are the string's
    EXPECT_EQ(json::parse(R"(["/* x */", "// y"])", jsonc())->to_string(), R"(["/* x */","// y"])");
    // nothing but a comment is no value
    EXPECT_EQ(json::parse("// just this", jsonc()).error().code(), errc::unexpected_end);
    EXPECT_EQ(json::parse("", jsonc()).error().code(), errc::unexpected_end);
}

TEST(Jsonc_Tests, TheStrictDefaultTakesNone) {
    EXPECT_EQ(json::parse("[1, // c\n 2]").error().code(), errc::syntax);
    EXPECT_EQ(json::parse("[1, 2,]").error().code(), errc::syntax);
    EXPECT_EQ(json::parse("{a: 1}").error().code(), errc::syntax);
    EXPECT_EQ(json::parse("['x']").error().code(), errc::syntax);
    EXPECT_EQ(json::parse("[0x10]").error().code(), errc::syntax);
    EXPECT_EQ(json::parse("[+1]").error().code(), errc::syntax);
    // comments and trailing commas do not bring the rest of JSON5
    EXPECT_FALSE(json::parse("{a: 1}", jsonc()));
    EXPECT_FALSE(json::parse("['x']", jsonc()));
}

TEST(Jsonc_Tests, TheReaders) {
    json::reader text(string("{\"a\": [1, /* c */ 2,], // d\n \"b\": true,}"), jsonc());
    EXPECT_EQ(tokens(text), "{|a|[|1|2|]|b|true|}|");
    // the offset of the next token: the text's own (a comment kept its bytes)
    json::reader at(string("[ /* c */ 1]"), jsonc());
    ASSERT_TRUE(at.next());
    EXPECT_EQ(at.offset(), 1u);
    ASSERT_TRUE(at.next());
    // JSON5: the translation's offsets taken back to the text
    json::reader five(string("{key: 'v', n: 0x1F}"), json5());
    std::vector<uint64_t> where;
    while (five.next()) {
        where.push_back(five.offset());
    }
    EXPECT_EQ(where, (std::vector<uint64_t>{1, 4, 9, 12, 18, 19}));
    // a stream in pieces
    for (size_t piece : {1, 2, 5}) {
        sgcl::io::reader in(make_tracked<dribble>(std::string("[1, // c\n 'two', {k: 3,},]"), piece));
        json::reader r(in, json5());
        EXPECT_EQ(tokens(r), "[|1|two|{|k|3|}|]|");
    }
    // an error of the translation, through the reader of a text and of a stream
    json::reader bad(string("[1, /* open"), jsonc());
    EXPECT_EQ(tokens(bad), "!1:5: a comment /* without its */");
    sgcl::io::reader in(make_tracked<dribble>(std::string("[1, /* open"), 2));
    json::reader bad_stream(in, jsonc());
    EXPECT_EQ(tokens(bad_stream), "!1:5: a comment /* without its */");
    // a stream that fails: its error, as without the options
    sgcl::io::reader broken(make_tracked<failing>(std::string("[1, 2")));
    auto f = json::parse(broken, jsonc());
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().code(), errc::io);
}

TEST(Jsonc_Tests, AStreamIsReadWholeWithinTheBound) {
    json::options o = jsonc();
    o.max_token_size = 16;
    sgcl::io::reader small(make_tracked<dribble>(std::string("[1, 2, 3,]"), 3));
    EXPECT_TRUE(json::parse(small, o));
    sgcl::io::reader exact(make_tracked<dribble>(std::string("[1, 2, 3, 4, 5,]"), 3));
    EXPECT_TRUE(json::parse(exact, o));
    sgcl::io::reader large(make_tracked<dribble>(std::string("[1, 2, 3, 4, 5, 6]"), 3));
    auto e = json::parse(large, o);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), errc::out_of_range);
}

TEST(Jsonc_Tests, TheTask) {
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        sgcl::io::reader in(make_tracked<dribble>(std::string("{host: 'a', /* x */ port: 8080,}"), 2));
        auto v = co_await json::async_parse(in, json5());
        if (!v || v->to_string() != R"({"host":"a","port":8080})") {
            co_return -1;
        }
        sgcl::io::reader typed(make_tracked<dribble>(std::string("{host: 'b', limit: Infinity}"), 3));
        auto s = co_await json::async_parse<server>(typed, json5());
        if (!s || s->host != "b" || !std::isinf(s->limit)) {
            co_return -2;
        }
        sgcl::io::reader bad(make_tracked<dribble>(std::string("[1, /* x"), 1));
        auto e = co_await json::async_parse(bad, jsonc());
        if (e || e.error().code() != errc::unexpected_end) {
            co_return -3;
        }
        co_return 1;
    }());
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}
