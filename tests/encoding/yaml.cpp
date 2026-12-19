//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// yaml: YAML 1.2.2 with the core schema. Against libyaml (tools/yaml_oracle.cpp
// writes yaml_tests.h): the graph of every document of the examples of the
// spec's chapter 2, of the edge cases of every construct, and of 600 documents
// the writer here wrote of random values, read here as libyaml reads them,
// each difference named with its reason. Then the core schema, the errors and
// their places, the billion laughs, the limits, the writer's round trip, and
// the boundaries of every member. The 600 documents of the header are the
// text the writer wrote when the header was made; what the writer writes
// today is read by libyaml live (WrittenTodayReadByLibyaml).
#include <tests/encoding/common.h>
#include <tests/encoding/document_values.h>
#include <tests/encoding/yaml_tests.h>
#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>
#endif

#include <bit>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <random>
#include <regex>
#include <sstream>
#include <string>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    std::string escape(const std::string& s) {
        std::string out;
        for (unsigned char c : s) {
            if (c == '\\' || c == '|') {
                out += '\\';
                out += char(c);
            } else if (c == '\0') {
                out += "\\0";
            } else if (c == '\n') {
                out += "\\n";
            } else {
                out += char(c);
            }
        }
        return out;
    }

    // The graph in the oracle's form (tools/yaml_oracle.cpp)
    void graph(const yaml& y, std::string& out) {
        std::string tag(y.tag().as_string_view());
        if (!tag.empty()) {
            out += "<" + tag + ">";
        }
        if (y.is_sequence()) {
            out += "[ ";
            for (auto& e : y.elements()) {
                graph(e, out);
            }
            out += "] ";
            return;
        }
        if (y.is_mapping()) {
            out += "{ ";
            for (auto& m : y.members()) {
                graph(m.key, out);
                graph(m.value, out);
            }
            out += "} ";
            return;
        }
        out += "nbifs"[int(y.type())];
        out += "|" + escape(std::string(y.text().as_string_view())) + "| ";
    }

    std::string graph_of(std::string_view text) {
        auto docs = yaml::parse_all(sgcl::string(text));
        if (!docs) {
            return "error";
        }
        std::string out;
        for (auto& d : *docs) {
            graph(d, out);
            out += "\n";
        }
        return out;
    }

    yaml y(const char* text) {
        auto v = yaml::parse(sgcl::string(text));
        if (!v) {
            throw std::runtime_error(std::string("bad test YAML: ") + text + ": " + std::string(v.error().message().as_string_view()));
        }
        return *v;
    }
}

TEST(Yaml_Tests, AsLibyamlReadsThem) {
    // where YAML 1.2 and libyaml (1.1) differ, by name: what the reading here gives
    std::map<std::string_view, std::string> differs = {
        // 1.2 §7.4: in a flow collection ':' before a flow indicator is a value
        // indicator; libyaml refuses it
        {"plain with trailing colon in flow", "[ { s|a| n|| } s|b| ] \n"},
        // §3.2.1.1: the keys of a mapping are unique; *k is the key "key"
        // again, which libyaml does not check
        {"anchors on keys and aliases as keys", "error"},
    };
    size_t compared = 0;
    for (auto& c : yaml_oracle::reads) {
        auto it = differs.find(c.name);
        std::string want = it == differs.end() ? std::string(c.graph) : it->second;
        EXPECT_EQ(graph_of(c.text), want) << c.name << "\n" << c.text;
        ++compared;
    }
    EXPECT_GT(compared, 650u);
}

TEST(Yaml_Tests, CoreSchema) {
    struct {
        const char* text;
        yaml::kind kind;
    } cases[] = {
        {"", yaml::kind::null}, {"~", yaml::kind::null}, {"null", yaml::kind::null}, {"Null", yaml::kind::null}, {"NULL", yaml::kind::null},
        {"nULL", yaml::kind::string}, {"true", yaml::kind::boolean}, {"True", yaml::kind::boolean}, {"TRUE", yaml::kind::boolean},
        {"tRUE", yaml::kind::string}, {"yes", yaml::kind::string}, {"on", yaml::kind::string}, {"0", yaml::kind::integer},
        {"-0", yaml::kind::integer}, {"+12", yaml::kind::integer}, {"0o17", yaml::kind::integer}, {"0o8", yaml::kind::string},
        {"-0o7", yaml::kind::string}, {"0x1fF", yaml::kind::integer}, {"0X1F", yaml::kind::string}, {"0x", yaml::kind::string},
        {"1_000", yaml::kind::string}, {"0b1", yaml::kind::string}, {"08", yaml::kind::integer}, {"1.5", yaml::kind::floating},
        {".5", yaml::kind::floating}, {"5.", yaml::kind::floating}, {"-.5e-3", yaml::kind::floating}, {"1e3", yaml::kind::floating},
        {"1E+3", yaml::kind::floating}, {"1e", yaml::kind::string}, {".", yaml::kind::string}, {".e3", yaml::kind::string},
        {".inf", yaml::kind::floating}, {"+.Inf", yaml::kind::floating}, {"-.INF", yaml::kind::floating}, {".iNf", yaml::kind::string},
        {".nan", yaml::kind::floating}, {"-.nan", yaml::kind::string}, {"12:30", yaml::kind::string}, {"2002-12-14", yaml::kind::string},
    };
    for (auto& c : cases) {
        auto v = yaml::parse(sgcl::string(std::string("v: ") + c.text));
        ASSERT_TRUE(v) << c.text;
        EXPECT_EQ((*v)["v"].type(), c.kind) << c.text;
        EXPECT_EQ((*v)["v"].text(), sgcl::string(c.text)) << c.text;
    }
    yaml n = y("[0o17, 0x1F, -12, 18446744073709551615, 18446744073709551616, -9223372036854775808, 1.5e300, 1e400, -.inf, .nan, 1e-400]");
    EXPECT_EQ(exact_int(n[0]), 15);
    EXPECT_EQ(exact_int(n[1]), 31);
    EXPECT_EQ(exact_int(n[2]), -12);
    EXPECT_FALSE(exact_uint(n[2]));
    EXPECT_EQ(exact_uint(n[3]), UINT64_MAX);
    EXPECT_FALSE(exact_int(n[3]));
    EXPECT_TRUE(n[4].is_integer());
    EXPECT_FALSE(exact_uint(n[4]));
    EXPECT_EQ(exact_double(n[4]), 18446744073709551616.0);
    EXPECT_EQ(exact_int(n[5]), INT64_MIN);
    EXPECT_EQ(exact_double(n[6]), 1.5e300);
    EXPECT_EQ(exact_double(n[7]), INFINITY);
    EXPECT_EQ(exact_double(n[8]), -INFINITY);
    EXPECT_TRUE(std::isnan(*exact_double(n[9])));
    EXPECT_EQ(exact_double(n[10]), 0.0);
    EXPECT_EQ(exact_bool(y("[True, FALSE]")[0]), true);
    EXPECT_EQ(exact_bool(y("[True, FALSE]")[1]), false);
    // quoted is a string whatever its text
    EXPECT_EQ(y("['1', \"true\", 'null']")[0].type(), yaml::kind::string);
    EXPECT_EQ(exact_string(y("['1', \"true\", 'null']")[2]), "null");
    // the core tags force the kind, and are no tag of the node
    yaml t = y("[!!str 1, !!int '7', !!float 3, !!bool 'true', !!null '', ! 12, !!str]");
    EXPECT_EQ(exact_string(t[0]), "1");
    EXPECT_EQ(exact_int(t[1]), 7);
    EXPECT_EQ(exact_double(t[2]), 3.0);
    EXPECT_EQ(exact_bool(t[3]), true);
    EXPECT_TRUE(t[4].is_null());
    EXPECT_EQ(exact_string(t[5]), "12");
    EXPECT_EQ(exact_string(t[6]), "");
    for (const char* bad : {"!!int x", "!!float x", "!!bool 1", "!!null 0", "!!seq x", "!!map x", "!!str [1]", "!!map [1]"}) {
        auto r = yaml::parse(bad);
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), errc::type_mismatch) << bad;
    }
    // an application's tag is kept, the handles resolved
    yaml app = y("%TAG !e! tag:example.com,2026:\n---\n[!Ref x, !e!point {x: 1}, !<urn:a> 1, !!binary aGk=]");
    EXPECT_EQ(app[0].tag(), "!Ref");
    EXPECT_EQ(exact_string(app[0]), "x");
    EXPECT_EQ(app[1].tag(), "tag:example.com,2026:point");
    EXPECT_TRUE(app[1].is_mapping());
    EXPECT_EQ(app[2].tag(), "urn:a");
    EXPECT_EQ(app[3].tag(), "tag:yaml.org,2002:binary");
    EXPECT_EQ(exact_string(app[3]), "aGk=");
}

TEST(Yaml_Tests, Errors) {
    struct {
        const char* text;
        errc code;
        uint32_t line;
        uint32_t column;
    } cases[] = {
        {"a: b: c", errc::syntax, 1, 5},
        {"a: [1, 2", errc::syntax, 1, 9},
        {"a: 'unterminated", errc::unexpected_end, 1, 4},
        {"a: \"bad \\q escape\"", errc::invalid_escape, 1, 9},
        {"- a\n b: c", errc::syntax, 2, 3},
        {"a: 1\na: 2", errc::duplicate_key, 2, 1},
        {"{a: 1, a: 2}", errc::duplicate_key, 1, 8},
        {"*x", errc::syntax, 1, 1},
        {"a: &x 1\nb: *y", errc::syntax, 2, 4},
        {"\ta: 1", errc::syntax, 1, 1},
        {"a:\n\t- b", errc::syntax, 2, 1},
        {"%YAML 2.0\n--- x", errc::syntax, 1, 1},
        {"!x!y z", errc::syntax, 1, 1},
        {"]", errc::syntax, 1, 1},
        {"a: @b", errc::syntax, 1, 4},
        {"a: b\n- c", errc::syntax, 2, 1},
        {"--- a\n--- b\nextra: 1\n:", errc::syntax, 3, 6},
        {"key: |0\n  x", errc::syntax, 1, 7},
        {"'a\n--- b'", errc::syntax, 2, 1},
        {"[a, , b]", errc::syntax, 1, 5},
        {"\"\\uD800\"", errc::invalid_escape, 1, 4},
    };
    for (auto& c : cases) {
        auto r = yaml::parse_all(c.text);
        ASSERT_FALSE(r) << c.text;
        EXPECT_EQ(r.error().code(), c.code) << c.text << ": " << r.error().message();
        EXPECT_EQ(r.error().line(), c.line) << c.text << ": " << r.error().message();
        EXPECT_EQ(r.error().column(), c.column) << c.text << ": " << r.error().message();
    }
    // invalid UTF-8, a second document where one is asked for
    auto bad = yaml::parse(sgcl::string("a: \"\xff\""));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::invalid_utf8);
    EXPECT_EQ(bad.error().column(), 5u);
    for (const char* bad : {"a: \x01", "a: \x7f", "a: \xc2\x82", "a: \xef\xbf\xbe", "\x00"}) {
        auto r = yaml::parse(sgcl::string(std::string_view(bad, std::strlen(bad) + (bad[0] == 0))));
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), errc::invalid_character) << bad;
    }
    EXPECT_TRUE(yaml::parse("a: \"\\x82\\uFFFE\\x01\"\nb: \xc2\x85x\tc"));   // escaped they are fine; NEL and a tab raw too
    auto two = yaml::parse("a\n---\nb");
    ASSERT_FALSE(two);
    EXPECT_EQ(two.error().message(), "2:1: a second document where one was expected");
    EXPECT_EQ(yaml::parse_all("a\n---\nb")->size(), 2u);
    // the duplicate keys allowed: the last wins
    yaml::options o;
    o.allow_duplicate_keys = true;
    EXPECT_EQ(exact_int(yaml::parse("a: 1\na: 2", o)->operator[]("a")), 2);
}

TEST(Yaml_Tests, BillionLaughs) {
    std::string bomb = "a: &a [\"lol\",\"lol\",\"lol\",\"lol\",\"lol\",\"lol\",\"lol\",\"lol\",\"lol\"]\n";
    char prev = 'a';
    for (char c = 'b'; c <= 'i'; ++c) {
        bomb += std::string(1, c) + ": &" + c + " [";
        for (int k = 0; k < 9; ++k) {
            bomb += std::string(k ? "," : "") + "*" + prev;
        }
        bomb += "]\n";
        prev = c;
    }
    auto r = yaml::parse(sgcl::string(bomb));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::limit_exceeded);
    // a few levels are fine, and the anchor's node is shared, not copied
    yaml::options o;
    o.max_alias_nodes = 1000;
    auto small = yaml::parse("a: &a [1, 2, 3]\nb: [*a, *a]\nc: *a", o);
    ASSERT_TRUE(small);
    EXPECT_EQ((*small)["b"][0].elements().data(), (*small)["a"].elements().data());
    o.max_alias_nodes = 7;
    EXPECT_EQ(yaml::parse("a: &a [1, 2, 3]\nb: [*a, *a]\nc: *a", o).error().code(), errc::limit_exceeded);
}

TEST(Yaml_Tests, Depth) {
    yaml::options o;
    o.max_depth = 3;
    EXPECT_TRUE(yaml::parse("[[[1]]]", o));
    EXPECT_EQ(yaml::parse("[[[[1]]]]", o).error().code(), errc::depth_limit);
    EXPECT_EQ(yaml::parse("a:\n b:\n  c:\n   d: 1", o).error().code(), errc::depth_limit);
    std::string deep(100000, '[');
    deep += std::string(100000, ']');
    EXPECT_EQ(yaml::parse(sgcl::string(deep)).error().code(), errc::depth_limit);
    // deep values made by hand: written, compared, hashed without recursion
    yaml v = yaml(1);
    for (int i = 0; i < 20000; ++i) {
        v = yaml::sequence({v});
    }
    EXPECT_EQ(v, v);
    (void)v.hash();
    auto text = v.to_string();
    EXPECT_GT(text.size(), 20000u);
    (void)v.to_json();
}

// max_depth holds for the graph through aliases. Counting the document's
// mapping as level 1: a's value reaches level 4, b (two levels and a's three
// under them) 6, c 8, d 10. At max_depth 8 the text is refused at d; the
// text up to b is taken, and what to_string writes of it (6 levels, the alias
// written out) reads back with the same options; at max_depth 5 b is past it.
// (Before: each was taken, only the nesting of the text itself counted.)
TEST(Yaml_Tests, DepthThroughAliases) {
    yaml::options o;
    o.max_depth = 8;
    const char* chain = "a: &a {k: {k: {k: 1}}}\nb: &b {k: {k: *a}}\nc: &c {k: {k: *b}}\nd: {k: {k: *c}}\n";
    auto r = yaml::parse(chain, o);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::depth_limit);
    auto up_to_b = yaml::parse("a: &a {k: {k: {k: 1}}}\nb: &b {k: {k: *a}}\n", o);
    ASSERT_TRUE(up_to_b);
    // what is written of it reads back with the same options
    auto again = yaml::parse(up_to_b->to_string(), o);
    ASSERT_TRUE(again);
    EXPECT_EQ(*again, *up_to_b);
    o.max_depth = 5;
    EXPECT_EQ(yaml::parse("a: &a {k: {k: {k: 1}}}\nb: &b {k: {k: *a}}\n", o).error().code(), errc::depth_limit);
}

// The nodes an alias brings weigh their indentation: a node one more per 32
// levels of the deepest of them. An anchor of 10 nodes (a sequence of 9
// scalars) under 63 sequences inside the document's mapping lies at level
// 65 with its own: 10 x (1 + 65/32) = 30, so a limit of 30 takes it and one
// of 29 refuses it; at level 2 it weighs 10.
TEST(Yaml_Tests, AliasNodesWeighTheirDepth) {
    std::string deep = "a: &a [1, 2, 3, 4, 5, 6, 7, 8, 9]\nb: ";
    for (int i = 0; i < 63; ++i) {
        deep += "[";
    }
    deep += "*a";
    deep += std::string(63, ']');
    deep += "\n";
    yaml::options o;
    o.max_alias_nodes = 30;
    EXPECT_TRUE(yaml::parse(sgcl::string(deep), o));
    o.max_alias_nodes = 29;
    EXPECT_EQ(yaml::parse(sgcl::string(deep), o).error().code(), errc::limit_exceeded);
    o.max_alias_nodes = 10;
    EXPECT_TRUE(yaml::parse("a: &a [1, 2, 3, 4, 5, 6, 7, 8, 9]\nb: *a\n", o));
}

TEST(Yaml_Tests, WrittenReadsBack) {
    std::mt19937_64 r(77);
    static const char* strings[] = {"plain", "", " lead", "trail ", "a: b", "#c", "- x", "true", "null", "12", "0o7", "multi\nline\n",
                                    "\ttab", "x\r\ny", "\x01", " \n i", "---", "...", "\xc2\x85", "\xef\xbb\xbf" "bom", "a\xe2\x80\xa8"
                                    "b", "日本"};
    std::function<yaml(int)> make = [&](int depth) -> yaml {
        switch (int(r() % (depth > 4 ? 6 : 8))) {
            case 0: return yaml();
            case 1: return yaml(bool(r() & 1));
            case 2: return yaml(int64_t(r()));
            case 3: return yaml(double(int64_t(r() % 1000)) / 8.0);
            case 4:
            case 5: return yaml(sgcl::string(strings[r() % (sizeof strings / sizeof *strings)]));
            case 6: {
                sgcl::vector<yaml> items;
                for (int i = int(r() % 4); i > 0; --i) {
                    items.push_back(make(depth + 1));
                }
                return r() % 5 == 0 ? yaml::tagged("!t", yaml::sequence(items)) : yaml::sequence(items);
            }
            default: {
                sgcl::vector<yaml::member> ms;
                for (int i = int(r() % 4); i > 0; --i) {
                    yaml key = r() % 5 == 0 ? make(depth + 2) : yaml(sgcl::string(strings[r() % (sizeof strings / sizeof *strings)]));
                    bool dup = false;
                    for (auto& m : ms) {
                        dup = dup || m.key == key;
                    }
                    if (!dup) {
                        ms.push_back(yaml::member{key, r() % 7 == 0 ? yaml::tagged("!x", make(depth + 1)) : make(depth + 1)});
                    }
                }
                return yaml::mapping(ms);
            }
        }
    };
    for (int i = 0; i < 3000; ++i) {
        yaml v = make(0);
        auto text = v.to_string();
        auto back = yaml::parse(text);
        ASSERT_TRUE(back) << text.as_string_view() << ": " << back.error().message().as_string_view();
        ASSERT_EQ(*back, v) << text.as_string_view();
        EXPECT_EQ(back->to_string(), text);
    }
}

TEST(Yaml_Tests, Writing) {
    yaml v = yaml::mapping({{"name", "x"}, {"list", yaml::sequence({1, 2.5, true, yaml()})}, {"empty", yaml::sequence({})},
                            {"map", yaml::mapping({})}, {"text", "line 1\nline 2\n"}, {"quote", "a: b"}, {"tagged", yaml::tagged("!Ref", "id")},
                            {yaml::sequence({1, 2}), "complex"}, {"nested", yaml::mapping({{"k", yaml::sequence({yaml::mapping({{"a", 1}, {"b", 2}})})}})}});
    EXPECT_EQ(std::string(v.to_string().as_string_view()),
              "name: x\n"
              "list:\n"
              "  - 1\n"
              "  - 2.5\n"
              "  - true\n"
              "  - null\n"
              "empty: []\n"
              "map: {}\n"
              "text: |\n"
              "  line 1\n"
              "  line 2\n"
              "quote: \"a: b\"\n"
              "tagged: !Ref id\n"
              "? - 1\n"
              "  - 2\n"
              ": complex\n"
              "nested:\n"
              "  k:\n"
              "    - a: 1\n"
              "      b: 2\n");
    EXPECT_EQ(std::string(yaml("x").to_string().as_string_view()), "x\n");
    EXPECT_EQ(std::string(yaml().to_string().as_string_view()), "null\n");
    EXPECT_EQ(std::string(yaml::sequence({}).to_string().as_string_view()), "[]\n");
    EXPECT_EQ(std::string(yaml(0.1).to_string().as_string_view()), "0.1\n");
    EXPECT_EQ(std::string(yaml(1.0).to_string().as_string_view()), "1.0\n");
    EXPECT_EQ(std::string(yaml(1e300).to_string().as_string_view()), "1e+300\n");
    EXPECT_EQ(std::string(yaml(-INFINITY).to_string().as_string_view()), "-.inf\n");
    EXPECT_EQ(std::string(yaml(NAN).to_string().as_string_view()), ".nan\n");
    EXPECT_EQ(std::string(yaml("  lead\nx").to_string().as_string_view()), "|2-\n    lead\n  x\n");
    EXPECT_EQ(std::string(yaml("keep\n\n").to_string().as_string_view()), "|+\n  keep\n\n");
    // a key past 1024 characters is explicit (§7.4.2), the characters YAML
    // has only escaped are escaped
    std::string long_key(1500, 'k');
    yaml lk = yaml::mapping({{sgcl::string(long_key), 1}, {"\xc2\x82\xef\xbf\xbf", "\x01"}});
    auto lt = lk.to_string();
    EXPECT_EQ(lt.as_string_view().substr(0, 2), "? ");
    EXPECT_NE(lt.as_string_view().find("\"\\x82\\uFFFF\": \"\\x01\""), std::string_view::npos);
    EXPECT_EQ(yaml::parse(lt).value(), lk);
    // what is read keeps its text: 0o14 is written 0o14
    EXPECT_EQ(std::string(y("[0o14, 0x1F, 1e3, ~, True]").to_string().as_string_view()), "- 0o14\n- 0x1F\n- 1e3\n- ~\n- True\n");
}

TEST(Yaml_Tests, Members) {
    yaml m = y("a: 1\nb: [x, y]\n? [k]\n: complex\n1: one");
    EXPECT_TRUE(m.is_mapping());
    EXPECT_EQ(m.size(), 4u);
    EXPECT_EQ(exact_int(m["a"]), 1);
    EXPECT_EQ(exact_string(m[sgcl::string("b")][1]), "y");
    EXPECT_EQ(exact_string(m[yaml::sequence({"k"})]), "complex");
    EXPECT_EQ(exact_string(m[yaml(1)]), "one");
    EXPECT_TRUE(m["missing"].is_null());
    EXPECT_TRUE(m.contains("a"));
    EXPECT_FALSE(m.contains("z"));
    EXPECT_EQ(m["b"][5].type(), yaml::kind::null);
    EXPECT_EQ(m["b"][-1].type(), yaml::kind::null);
    EXPECT_EQ(m.members().size(), 4u);
    EXPECT_EQ(m["b"].elements().size(), 2u);
    EXPECT_TRUE(m["a"].elements().empty());
    EXPECT_EQ(m["a"].as_int(9), 1);
    EXPECT_EQ(m["b"].as_int(9), 9);
    EXPECT_FALSE(m["a"].is_string());
    EXPECT_EQ(m["a"].as_double(0), 1.0);
    EXPECT_EQ(m["a"].as_bool(true), true);
    EXPECT_EQ(m["a"].as_uint(5u), 1u);
    // new versions
    EXPECT_EQ(exact_int(m.set("a", 2)["a"]), 2);
    EXPECT_EQ(m.set("c", 3).size(), 5u);
    EXPECT_EQ(m.erase("a").size(), 3u);
    EXPECT_EQ(m["b"].push_back("z").size(), 3u);
    EXPECT_EQ(exact_string(m["b"].set(0, "w")[0]), "w");
    EXPECT_EQ(exact_string(m["b"].erase(0)[0]), "y");
    EXPECT_EQ(yaml().push_back(1).size(), 1u);
    EXPECT_EQ(m.size(), 4u);   // unchanged
    // tags survive the new versions
    yaml t = yaml::tagged("!T", yaml::mapping({{"a", 1}}));
    EXPECT_EQ(t.set("b", 2).tag(), "!T");
    EXPECT_EQ(yaml::tagged("!U", t).tag(), "!U");
    // equality by the value read
    EXPECT_EQ(y("0x10"), y("16"));
    EXPECT_EQ(y("1e1"), y("10.0"));
    EXPECT_NE(y("1"), y("1.0"));
    EXPECT_EQ(y(".nan"), y(".NaN"));
    EXPECT_EQ(y("{a: 1, b: 2}"), y("{b: 2, a: 1}"));
    EXPECT_EQ(y("{a: 1, b: 2}").hash(), y("{b: 2, a: 1}").hash());
    EXPECT_EQ(y("0x10").hash(), y("16").hash());
    EXPECT_NE(y("!a x"), y("x"));
    EXPECT_EQ(std::hash<yaml>()(m), m.hash());
}

TEST(Yaml_Tests, Json) {
    yaml v = y("a: [1, 2.5, true, ~, x]\n? [k]\n: c\n.inf: .inf");
    EXPECT_EQ(std::string(v.to_json().to_string().as_string_view()), R"({"a":[1,2.5,true,null,"x"],"[k]":"c",".inf":null})");
    auto j = json::parse(R"({"n":18446744073709551615,"f":0.1,"s":"t","l":[{}],"z":null})").value();
    yaml from = yaml::from_json(j);
    EXPECT_EQ(exact_uint(from["n"]), UINT64_MAX);
    EXPECT_EQ(exact_double(from["f"]), 0.1);
    EXPECT_EQ(from.to_json(), j);
    EXPECT_EQ(std::string(from.to_string().as_string_view()), "n: 18446744073709551615\nf: 0.1\ns: t\nl:\n  - {}\nz: null\n");
}

TEST(Yaml_Tests, Boundaries) {
    yaml none;
    EXPECT_TRUE(none.is_null());
    EXPECT_EQ(none.text(), "");
    EXPECT_TRUE(yaml::parse("%FOO bar\n--- x"));   // a reserved directive is passed over
    EXPECT_EQ(none.tag(), "");
    EXPECT_EQ(none, yaml(nullptr));
    EXPECT_EQ(none, y("~"));
    EXPECT_EQ(none.size(), 0u);
    EXPECT_FALSE(exact_bool(none));
    EXPECT_FALSE(exact_string(none));
    // empty texts, comments alone, a document marker alone
    EXPECT_TRUE(yaml::parse("")->is_null());
    EXPECT_TRUE(yaml::parse("# only a comment\n")->is_null());
    EXPECT_EQ(yaml::parse_all("")->size(), 0u);
    EXPECT_EQ(yaml::parse_all("---")->size(), 1u);
    EXPECT_EQ(yaml::parse_all("--- \n...\n--- x")->size(), 2u);
    EXPECT_EQ(exact_int(yaml::parse("\xef\xbb\xbf" "a: 1")->operator[]("a")), 1);
    // a moved value is a copy of the handle
    yaml a = y("[1]");
    yaml b = std::move(a);
    EXPECT_EQ(b.size(), 1u);
    // every prefix of a document fails or reads, never faults
    std::string text = "a: [1, {b: 'c'}]\nd: |\n  e\nf: \"g\\n\"\n- h";
    for (size_t n = 0; n <= text.size(); ++n) {
        (void)yaml::parse_all(sgcl::string(text.substr(0, n)));
    }
    // a stream, to its end
    std::string doc = "a: 1\nb: [2, 3]\n";
    for (size_t piece : {1, 3, 4096}) {
        sgcl::io::reader in(make_tracked<dribble>(doc, piece));
        auto r = yaml::parse(in);
        ASSERT_TRUE(r);
        EXPECT_EQ(exact_int((*r)["b"][1]), 3);
    }
    sgcl::io::reader bad(make_tracked<failing>("a: 1"));
    EXPECT_EQ(yaml::parse(bad).error().code(), errc::io);
    auto t = sgcl::async::spawn([](std::string doc) -> sgcl::async::task<int> {
        sgcl::io::reader in(make_tracked<dribble>(doc, 2));
        auto r = co_await yaml::async_parse(in);
        co_return r && exact_int((*r)["a"]) == 1 ? 1 : -1;
    }(doc));
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

#if !defined(_WIN32)
namespace {
    // The kind the core schema of YAML 1.2.2 (section 10.3.2, the regular
    // expressions of its table) gives a plain scalar: n, b, i, f or s
    char core_kind(const std::string& v) {
        static const std::regex null_re("null|Null|NULL|~|");
        static const std::regex bool_re("true|True|TRUE|false|False|FALSE");
        static const std::regex int_re("[-+]?[0-9]+|0o[0-7]+|0x[0-9a-fA-F]+");
        static const std::regex float_re("[-+]?(\\.[0-9]+|[0-9]+(\\.[0-9]*)?)([eE][-+]?[0-9]+)?|[-+]?\\.(inf|Inf|INF)|\\.nan|\\.NaN|\\.NAN");
        if (std::regex_match(v, null_re)) {
            return 'n';
        }
        if (std::regex_match(v, bool_re)) {
            return 'b';
        }
        if (std::regex_match(v, int_re)) {
            return 'i';
        }
        if (std::regex_match(v, float_re)) {
            return 'f';
        }
        return 's';
    }

    // libyaml_graph's line made whole: each "P:<hex>|" of a plain scalar
    // replaced by its kind and its escaped value; a null's text dropped (a
    // null made here has none, the writer writes "null"), and so in the
    // graph of the tree written
    std::string resolved(const std::string& g) {
        std::string out;
        size_t i = 0;
        while (i < g.size()) {
            const bool boundary = i == 0 || g[i - 1] == ' ' || g[i - 1] == '>' || g[i - 1] == '\t';
            if (boundary && g.compare(i, 2, "P:") == 0) {
                const size_t bar = g.find('|', i + 2);
                std::string v;
                for (size_t k = i + 2; k + 1 < bar; k += 2) {
                    v += char(std::stoi(g.substr(k, 2), nullptr, 16));
                }
                const char kind = core_kind(v);
                out += kind;
                out += kind == 'n' ? "||" : "|" + escape(v) + "|";
                i = bar + 1;
                continue;
            }
            out += g[i++];
        }
        return out;
    }

    std::string without_null_texts(const std::string& g) {
        std::string out;
        size_t i = 0;
        while (i < g.size()) {
            const bool boundary = i == 0 || g[i - 1] == ' ' || g[i - 1] == '>' || g[i - 1] == '\t';
            if (boundary && g.compare(i, 2, "n|") == 0) {
                const size_t bar = g.find("| ", i + 2);
                out += "n||";
                i = bar + 1;
                continue;
            }
            out += g[i++];
        }
        return out;
    }
}

// What the writer writes today read by libyaml (inventory 1273,
// encoding.16, part 6 point 2: the header holds the text the writer wrote
// when it was made; tests/encoding/yaml/libyaml_graph.c, Homebrew's libyaml
// linked statically, compiled here as tools/yaml_oracle.cpp is). The
// documents: the 600 of the header's generator, each read here from the
// header's text and written again (their text kept: a number or a null is
// written as it was read); 1500 random values of WrittenReadsBack's
// generator, tags among them; and the forms that break a reader: strings
// that need quoting or escaping (blanks at the ends, '#', ':', '- ', '? ',
// quotes, controls, a line feed, a document marker, text that reads as a
// number, a boolean or null in the core schema or in YAML 1.1, an
// indicator first), multi-line scalars of every chomping and keys of
// several lines, empty sequences and mappings, nested ones, complex keys,
// a key past 1024 characters, the floats inf and nan. The graph libyaml
// reads, each plain scalar's kind decided here by the core schema's
// expressions, is held equal to the graph written. One query. Runs in about
// 0.5 s.
TEST(Yaml_Tests, WrittenTodayReadByLibyaml) {
    const std::string root = "/opt/homebrew/opt/libyaml";
    if (!std::filesystem::exists(root + "/lib/libyaml.a")) {
        GTEST_SKIP() << "no libyaml at " << root;
    }
    const std::string reader = enc_ref::c_helper("libyaml_graph", "tests/encoding/yaml/libyaml_graph.c",
                                                 "-I" + enc_ref::q(root + "/include") + " " + enc_ref::q(root + "/lib/libyaml.a"));
    if (reader.empty()) {
        GTEST_SKIP() << "the libyaml helper does not build (no cc?)";
    }
    sgcl::vector<yaml> values;
    std::vector<std::string> named;
    auto add = [&](std::string name, const yaml& v) {
        named.push_back(std::move(name));
        values.push_back(v);
    };
    for (auto& c : yaml_oracle::reads) {
        if (std::string_view(c.name).rfind("written ", 0) == 0) {
            add(std::string(c.name), y(std::string(c.text).c_str()));
        }
    }
    ASSERT_EQ(values.size(), 600u);
    std::mt19937_64 r(15990016);
    static const char* strings[] = {"plain", "", " lead", "trail ", "a: b", "#c", "a #b", "- x", "? y", ": z", "true", "null", "12", "0o7",
                                    "1.5", ".inf", ".nan", "yes", "no", "on", "off", "~", "Null", "0x1F", "1_000", "multi\nline\n", "end\n\n",
                                    "\ttab", "x\r\ny", "\x01", " \n i", "---", "...", "--- x", "|d", ">e", "%f", "@g", "`h", "!c", "&b", "*a",
                                    "[flow]", "{x}", "a,b", "quote\"s", "it's", "back\\slash", "\xc2\x85", "\xef\xbb\xbf" "bom", "a\xe2\x80\xa8" "b",
                                    "\xe6\x97\xa5\xe6\x9c\xac", "\xf0\x9f\x98\x80", "keep\n\n", "  lead\nx"};
    std::function<yaml(int)> make = [&](int depth) -> yaml {
        switch (int(r() % (depth > 4 ? 6 : 8))) {
            case 0: return yaml();
            case 1: return yaml(bool(r() & 1));
            case 2: return yaml(int64_t(r()));
            case 3: return r() % 4 ? yaml(double(int64_t(r() % 1000)) / 8.0) : yaml(std::bit_cast<double>(r()));
            case 4:
            case 5: return yaml(sgcl::string(strings[r() % std::size(strings)]));
            case 6: {
                sgcl::vector<yaml> items;
                for (int i = int(r() % 4); i > 0; --i) {
                    items.push_back(make(depth + 1));
                }
                return r() % 5 == 0 ? yaml::tagged("!t", yaml::sequence(items)) : yaml::sequence(items);
            }
            default: {
                sgcl::vector<yaml::member> ms;
                for (int i = int(r() % 4); i > 0; --i) {
                    yaml key = r() % 5 == 0 ? make(depth + 2) : yaml(sgcl::string(strings[r() % std::size(strings)]));
                    bool dup = false;
                    for (auto& m : ms) {
                        dup = dup || m.key == key;
                    }
                    if (!dup) {
                        ms.push_back(yaml::member{key, r() % 7 == 0 ? yaml::tagged("!x", make(depth + 1)) : make(depth + 1)});
                    }
                }
                return yaml::mapping(ms);
            }
        }
    };
    for (int i = 0; i < 1500; ++i) {
        add("random " + std::to_string(i), make(0));
    }
    sgcl::vector<yaml::member> as_values, as_keys;
    for (size_t i = 0; i < std::size(strings); ++i) {
        as_values.push_back(yaml::member{yaml(sgcl::string("k" + std::to_string(i))), yaml(sgcl::string(strings[i]))});
        as_keys.push_back(yaml::member{yaml(sgcl::string(strings[i])), yaml(int64_t(i))});
    }
    add("strings as values", yaml::mapping(as_values));
    add("strings as keys", yaml::mapping(as_keys));
    sgcl::vector<yaml> as_items;
    for (const char* s : strings) {
        as_items.push_back(yaml(sgcl::string(s)));
    }
    add("strings as items", yaml::sequence(as_items));
    add("empty and nested", yaml::mapping({{"es", yaml::sequence({})}, {"em", yaml::mapping({})}, {"ss", yaml::sequence({yaml::sequence({}), yaml::mapping({})})},
                                           {"deep", yaml::sequence({yaml::sequence({yaml::mapping({{"a", yaml::sequence({1, yaml::mapping({{"b", 2}})})}})})})},
                                           {yaml::sequence({1, 2}), "complex key"}, {yaml::mapping({{"k", "v"}}), "mapping key"},
                                           {yaml::sequence({}), "empty key"}}));
    add("numbers", yaml::sequence({yaml(INT64_MIN), yaml(INT64_MAX), yaml(double(INFINITY)), yaml(-double(INFINITY)), yaml(double(NAN)), yaml(-0.0),
                                   yaml(5e-324), yaml(1.7976931348623157e308), yaml(0.1), yaml(1e16), yaml(1.0)}));
    add("a long key", yaml::mapping({{sgcl::string(std::string(1500, 'k')), 1}, {sgcl::string(std::string(1500, 'q') + "\n"), "v"}}));
    add("top scalar", yaml("a: b"));
    add("top null", yaml());
    std::string list;
    std::vector<std::string> want, names, written;
    for (size_t k = 0; k < values.size(); ++k) {
        const std::string text(values[k].to_string().as_string_view());
        list += "#%%% " + named[k] + "\n" + text;
        std::string g;
        graph(values[k], g);
        g += "\n";
        std::string flat;
        for (char c : g) {
            flat += c == '\n' ? std::string("\\n") : std::string(1, c);
        }
        want.push_back(named[k] + "\t" + without_null_texts(flat));
        names.push_back(named[k]);
        written.push_back(text);
    }
    list += "#%%% end\n";
    sgcl_test::TempDir dir("yaml-libyaml");
    enc_ref::put(dir.path() / "written.yaml-list", list);
    enc_ref::runs runs("yaml by libyaml");
    auto res = runs(enc_ref::q(reader) + " " + enc_ref::q((dir.path() / "written.yaml-list").string()), 120);
    ASSERT_EQ(res.status, 0) << res.err;
    std::istringstream got(res.out);
    std::string line;
    size_t k = 0;
    for (; std::getline(got, line); ++k) {
        ASSERT_LT(k, want.size());
        EXPECT_EQ(resolved(line), want[k]) << names[k] << ":\n" << written[k];
    }
    EXPECT_EQ(k, want.size());
}
#endif
