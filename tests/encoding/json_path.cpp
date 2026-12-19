//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json_path (RFC 9535). No implementation of JSONPath is on the machine to
// hold it against, so it is held to the RFC itself: every example of its
// tables — the bookstore of §1.5, the name, wildcard, index and slice
// selectors, the filters of Table 12, the comparisons of §2.3.5.3, the
// well-typedness of Table 14, the descendants of Table 15, null in Table 16,
// the normalized paths of Table 17 — with the nodes in the RFC's order where
// it gives one and as a multiset where it does not (members of an object).
// Then the grammar at its edges (white space, integers, string escapes,
// surrogates), I-Regexp (RFC 9485) as match and search read it, json::query,
// the empty query and a copied one.
#include <tests/encoding/common.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    json doc(const char* text) {
        return json::parse(text).value();
    }

    // The values as one JSON array, in the order selected
    std::string selected(const char* query, const json& value) {
        auto q = json_path::parse(query);
        if (!q) {
            return "!" + std::string(q.error().message().as_string_view());
        }
        auto values = q->select(value);
        vector<json> v(values.begin(), values.end());
        return std::string(json::array(v).to_string().as_string_view());
    }

    // The same as a multiset: the texts sorted
    std::string selected_sorted(const char* query, const json& value) {
        auto q = json_path::parse(query);
        if (!q) {
            return "!" + std::string(q.error().message().as_string_view());
        }
        std::vector<std::string> texts;
        for (const auto& v : q->select(value)) {
            texts.push_back(std::string(v.to_string().as_string_view()));
        }
        std::sort(texts.begin(), texts.end());
        std::string s = "[";
        for (size_t i = 0; i < texts.size(); ++i) {
            s += (i ? "," : "") + texts[i];
        }
        return s + "]";
    }

    std::string paths(const char* query, const json& value) {
        std::string s;
        for (const auto& n : json_path(query).nodes(value)) {
            s += std::string(n.path.as_string_view()) + " ";
        }
        return s;
    }

    const char* Bookstore = R"({ "store": {
        "book": [
          { "category": "reference", "author": "Nigel Rees", "title": "Sayings of the Century", "price": 8.95 },
          { "category": "fiction", "author": "Evelyn Waugh", "title": "Sword of Honour", "price": 12.99 },
          { "category": "fiction", "author": "Herman Melville", "title": "Moby Dick", "isbn": "0-553-21311-3", "price": 8.99 },
          { "category": "fiction", "author": "J. R. R. Tolkien", "title": "The Lord of the Rings", "isbn": "0-395-19395-8", "price": 22.99 }
        ],
        "bicycle": { "color": "red", "price": 399 }
      } })";
}

// RFC 9535 §1.5, Table 2
TEST(JsonPath_Tests, TheBookstore) {
    json b = doc(Bookstore);
    EXPECT_EQ(selected("$.store.book[*].author", b), R"(["Nigel Rees","Evelyn Waugh","Herman Melville","J. R. R. Tolkien"])");
    EXPECT_EQ(selected("$..author", b), R"(["Nigel Rees","Evelyn Waugh","Herman Melville","J. R. R. Tolkien"])");
    EXPECT_EQ(json_path("$.store.*").select(b).size(), 2u);
    EXPECT_EQ(selected("$.store..price", b), "[8.95,12.99,8.99,22.99,399]");
    EXPECT_EQ(selected("$..book[2]", b), R"([{"category":"fiction","author":"Herman Melville","title":"Moby Dick","isbn":"0-553-21311-3","price":8.99}])");
    EXPECT_EQ(selected("$..book[2].author", b), R"(["Herman Melville"])");
    EXPECT_EQ(selected("$..book[2].publisher", b), "[]");
    EXPECT_EQ(selected("$..book[-1].title", b), R"(["The Lord of the Rings"])");
    EXPECT_EQ(selected("$..book[0,1].title", b), R"(["Sayings of the Century","Sword of Honour"])");
    EXPECT_EQ(selected("$..book[:2].title", b), R"(["Sayings of the Century","Sword of Honour"])");
    EXPECT_EQ(selected("$..book[?@.isbn].title", b), R"(["Moby Dick","The Lord of the Rings"])");
    EXPECT_EQ(selected("$..book[?@.price<10].title", b), R"(["Sayings of the Century","Moby Dick"])");
    EXPECT_EQ(json_path("$..*").select(b).size(), 27u);
}

// Tables 5–9: the name, wildcard, index and slice selectors
TEST(JsonPath_Tests, TheSelectors) {
    json n = doc(R"({"o": {"j j": {"k.k": 3}}, "'": {"@": 2}})");
    EXPECT_EQ(selected("$.o['j j']", n), R"([{"k.k":3}])");
    EXPECT_EQ(selected("$.o['j j']['k.k']", n), "[3]");
    EXPECT_EQ(selected(R"($.o["j j"]["k.k"])", n), "[3]");
    EXPECT_EQ(selected(R"($["'"]["@"])", n), "[2]");
    json w = doc(R"({"o": {"j": 1, "k": 2}, "a": [5, 3]})");
    EXPECT_EQ(selected_sorted("$[*]", w), R"([[5,3],{"j":1,"k":2}])");
    EXPECT_EQ(selected_sorted("$.o[*]", w), "[1,2]");
    EXPECT_EQ(selected_sorted("$.o[*, *]", w), "[1,1,2,2]");
    EXPECT_EQ(selected("$.a[*]", w), "[5,3]");
    json i = doc(R"(["a","b"])");
    EXPECT_EQ(selected("$[1]", i), R"(["b"])");
    EXPECT_EQ(selected("$[-2]", i), R"(["a"])");
    EXPECT_EQ(selected("$[2]", i), "[]");
    EXPECT_EQ(selected("$[-3]", i), "[]");
    json s = doc(R"(["a", "b", "c", "d", "e", "f", "g"])");
    EXPECT_EQ(selected("$[1:3]", s), R"(["b","c"])");
    EXPECT_EQ(selected("$[5:]", s), R"(["f","g"])");
    EXPECT_EQ(selected("$[1:5:2]", s), R"(["b","d"])");
    EXPECT_EQ(selected("$[5:1:-2]", s), R"(["f","d"])");
    EXPECT_EQ(selected("$[::-1]", s), R"(["g","f","e","d","c","b","a"])");
    EXPECT_EQ(selected("$[::0]", s), "[]");
    EXPECT_EQ(selected("$[-100:100]", s), R"(["a","b","c","d","e","f","g"])");
    EXPECT_EQ(selected("$[100:-100:-1]", s), R"(["g","f","e","d","c","b","a"])");
    EXPECT_EQ(selected("$[ 1 : 3 : 1 ]", s), R"(["b","c"])");
    // a selector of another kind's value selects nothing
    EXPECT_EQ(selected("$.o[0]", w), "[]");
    EXPECT_EQ(selected("$.a.x", w), "[]");
    EXPECT_EQ(selected("$.a[1:]", doc(R"({"a": {"x": 1}})")), "[]");
}

// Table 12: the filters
TEST(JsonPath_Tests, TheFilters) {
    json f = doc(R"({"a": [3, 5, 1, 2, 4, 6, {"b": "j"}, {"b": "k"}, {"b": {}}, {"b": "kilo"}],
                     "o": {"p": 1, "q": 2, "r": 3, "s": 5, "t": {"u": 6}}, "e": "f"})");
    EXPECT_EQ(selected("$.a[?@.b == 'kilo']", f), R"([{"b":"kilo"}])");
    EXPECT_EQ(selected("$.a[?(@.b == 'kilo')]", f), R"([{"b":"kilo"}])");
    EXPECT_EQ(selected("$.a[?@>3.5]", f), "[5,4,6]");
    EXPECT_EQ(selected("$.a[?@.b]", f), R"([{"b":"j"},{"b":"k"},{"b":{}},{"b":"kilo"}])");
    EXPECT_EQ(selected_sorted("$[?@.*]", f), R"([[3,5,1,2,4,6,{"b":"j"},{"b":"k"},{"b":{}},{"b":"kilo"}],{"p":1,"q":2,"r":3,"s":5,"t":{"u":6}}])");
    EXPECT_EQ(selected("$[?@[?@.b]]", f), R"([[3,5,1,2,4,6,{"b":"j"},{"b":"k"},{"b":{}},{"b":"kilo"}]])");
    EXPECT_EQ(selected_sorted("$.o[?@<3, ?@<3]", f), "[1,1,2,2]");
    EXPECT_EQ(selected("$.a[?@<2 || @.b == \"k\"]", f), R"([1,{"b":"k"}])");
    EXPECT_EQ(selected("$.a[?match(@.b, \"[jk]\")]", f), R"([{"b":"j"},{"b":"k"}])");
    EXPECT_EQ(selected("$.a[?search(@.b, \"[jk]\")]", f), R"([{"b":"j"},{"b":"k"},{"b":"kilo"}])");
    EXPECT_EQ(selected_sorted("$.o[?@>1 && @<4]", f), "[2,3]");
    EXPECT_EQ(selected("$.o[?@.u || @.x]", f), R"([{"u":6}])");
    EXPECT_EQ(selected("$.a[?@.b == $.x]", f), "[3,5,1,2,4,6]");
    EXPECT_EQ(json_path("$.a[?@ == @]").select(f).size(), 10u);
    EXPECT_EQ(selected("$.a[?!@.b]", f), "[3,5,1,2,4,6]");
    EXPECT_EQ(selected("$.a[?!(@ > 2)]", f), R"([1,2,{"b":"j"},{"b":"k"},{"b":{}},{"b":"kilo"}])");
}

// §2.3.5.3: the comparisons, each over every child of the root (two) or none
TEST(JsonPath_Tests, TheComparisons) {
    json c = doc(R"({"obj": {"x": "y"}, "arr": [2, 3]})");
    struct Case {
        const char* expr;
        bool holds;
    };
    for (const Case& k : {Case{"$.absent1 == $.absent2", true}, Case{"$.absent1 <= $.absent2", true}, Case{"$.absent == 'g'", false},
                          Case{"$.absent1 != $.absent2", false}, Case{"$.absent != 'g'", true}, Case{"1 <= 2", true}, Case{"1 > 2", false},
                          Case{"13 == '13'", false}, Case{"'a' <= 'b'", true}, Case{"'a' > 'b'", false}, Case{"$.obj == $.arr", false},
                          Case{"$.obj != $.arr", true}, Case{"$.obj == $.obj", true}, Case{"$.obj != $.obj", false}, Case{"$.arr == $.arr", true},
                          Case{"$.arr != $.arr", false}, Case{"$.obj == 17", false}, Case{"$.obj != 17", true}, Case{"$.obj <= $.arr", false},
                          Case{"$.obj < $.arr", false}, Case{"$.obj <= $.obj", true}, Case{"$.arr <= $.arr", true}, Case{"1 <= $.arr", false},
                          Case{"1 >= $.arr", false}, Case{"1 > $.arr", false}, Case{"1 < $.arr", false}, Case{"true <= true", true},
                          Case{"true > true", false}, Case{"1 == 1.0", true}, Case{"1e2 == 100", true}, Case{"-0 == 0", true},
                          Case{"null == null", true}, Case{"'\\u00e9' == 'é'", true}, Case{"'é' > 'z'", true}}) {
        std::string q = std::string("$[?") + k.expr + "]";
        auto p = json_path::parse(string(q));
        ASSERT_TRUE(p) << q << ": " << p.error().message();
        EXPECT_EQ(p->select(c).size(), k.holds ? 2u : 0u) << q;
    }
}

// Table 14: well typed or not, refused when compiled
TEST(JsonPath_Tests, WellTyped) {
    for (const char* ok : {"$[?length(@) < 3]", "$[?count(@.*) == 1]", "$[?match(@.timezone, 'Europe/.*')]", "$[?value(@..color) == \"red\"]",
                           "$[?length(@.a) == 1]", "$[?count($..x) > 0]", "$[?search(@, $.p)]", "$[?length(value(@..x)) == 2]"}) {
        EXPECT_TRUE(json_path::parse(ok)) << ok;
    }
    for (const char* bad : {"$[?length(@.*) < 3]", "$[?count(1) == 1]", "$[?count(foo(@.*)) == 1]", "$[?match(@.timezone, 'Europe/.*') == true]",
                            "$[?value(@..color)]", "$[?length(@)]", "$[?@.* == 1]", "$[?1]", "$[?'a']", "$[?true]", "$[?@..x == 1]",
                            "$[?match(@.*, 'a')]", "$[?count(@) == count(@) == 1]", "$[?length(@, @) == 1]", "$[?Length(@) == 1]"}) {
        auto p = json_path::parse(bad);
        EXPECT_FALSE(p) << bad;
        if (!p) {
            EXPECT_EQ(p.error().code(), errc::syntax) << bad;
        }
    }
    json t = doc(R"([{"timezone": "Europe/Warsaw"}, {"timezone": "America/New_York"}, {"timezone": 7}])");
    EXPECT_EQ(selected("$[?match(@.timezone, 'Europe/.*')].timezone", t), R"(["Europe/Warsaw"])");
    json l = doc(R"(["ab", "żółw", [1, 2], {"a": 1}, 5, null])");
    EXPECT_EQ(selected("$[?length(@) == 2]", l), R"(["ab",[1,2]])");
    EXPECT_EQ(selected("$[?length(@) == 4]", l), R"(["żółw"])");
    EXPECT_EQ(selected("$[?length(@) == 1]", l), R"([{"a":1}])");
    json v = doc(R"([{"c": "red"}, {"x": {"c": "red"}, "y": {"c": "blue"}}, {"x": [{"c": "red"}]}])");
    EXPECT_EQ(json_path("$[?value(@..c) == 'red']").select(v).size(), 2u);
    EXPECT_EQ(json_path("$[?count(@..c) == 2]").select(v).size(), 1u);
}

// Table 15: descendants
TEST(JsonPath_Tests, TheDescendants) {
    json d = doc(R"({"o": {"j": 1, "k": 2}, "a": [5, 3, [{"j": 4}, {"k": 6}]]})");
    EXPECT_EQ(selected_sorted("$..j", d), "[1,4]");
    EXPECT_EQ(selected_sorted("$..[0]", d), R"([5,{"j":4}])");
    EXPECT_EQ(json_path("$..[*]").select(d).size(), 11u);
    EXPECT_EQ(json_path("$..*").select(d).size(), 11u);
    EXPECT_EQ(selected("$..o", d), R"([{"j":1,"k":2}])");
    EXPECT_EQ(selected_sorted("$.o..[*, *]", d), "[1,1,2,2]");
    EXPECT_EQ(selected("$.a..[0, 1]", d), R"([5,3,{"j":4},{"k":6}])");
    // a node before the ones under it
    EXPECT_EQ(paths("$..[0]", doc("[[[1]]]")), "$[0] $[0][0] $[0][0][0] ");
}

// Table 16: null is a value
TEST(JsonPath_Tests, Null) {
    json n = doc(R"({"a": null, "b": [null], "c": [{}], "null": 1})");
    EXPECT_EQ(selected("$.a", n), "[null]");
    EXPECT_EQ(selected("$.a[0]", n), "[]");
    EXPECT_EQ(selected("$.a.d", n), "[]");
    EXPECT_EQ(selected("$.b[0]", n), "[null]");
    EXPECT_EQ(selected("$.b[*]", n), "[null]");
    EXPECT_EQ(selected("$.b[?@]", n), "[null]");
    EXPECT_EQ(selected("$.b[?@==null]", n), "[null]");
    EXPECT_EQ(selected("$.c[?@.d==null]", n), "[]");
    EXPECT_EQ(selected("$.null", n), "[1]");
}

// Table 17: the normalized paths
TEST(JsonPath_Tests, NormalizedPaths) {
    json n = doc(R"({"a": 1, "b": [10, 20], "\u000b": 2, "'": 3, "\\": 4, "\n\t\b\f\r": 5, "\u0001": 6, "ż": 7})");
    EXPECT_EQ(paths("$.a", n), "$['a'] ");
    EXPECT_EQ(paths("$.b[1]", n), "$['b'][1] ");
    EXPECT_EQ(paths("$.b[-1]", n), "$['b'][1] ");
    EXPECT_EQ(paths("$['\\u000b']", n), "$['\\u000b'] ");
    EXPECT_EQ(paths("$[\"'\"]", n), "$['\\''] ");
    EXPECT_EQ(paths("$['\\\\']", n), "$['\\\\'] ");
    EXPECT_EQ(paths("$['\\n\\t\\b\\f\\r']", n), "$['\\n\\t\\b\\f\\r'] ");
    EXPECT_EQ(paths("$['\\u0001']", n), "$['\\u0001'] ");
    EXPECT_EQ(paths("$.ż", n), "$['ż'] ");
    EXPECT_EQ(paths("$", n), "$ ");
    // a normalized path is a query that selects the node again
    for (const auto& node : json_path("$..*").nodes(n)) {
        auto again = json_path(node.path).select(n);
        ASSERT_EQ(again.size(), 1u) << node.path;
        EXPECT_EQ(again[0], node.value);
    }
}

TEST(JsonPath_Tests, TheGrammarAtItsEdges) {
    json v = doc(R"({"a": {"b": [1, 2, 3]}, "k-1": 1, "_x": 2, "x1": 3})");
    // white space between segments and inside brackets and filters, never around the query
    EXPECT_EQ(selected("$ .a .b [ 0 ]", v), "[1]");
    EXPECT_EQ(selected("$.a.b[ ?@ > 1 && @ < 3 ]", v), "[2]");
    EXPECT_EQ(selected("$['k-1']", v), "[1]");
    EXPECT_EQ(selected("$._x", v), "[2]");
    EXPECT_EQ(selected("$.x1", v), "[3]");
    struct Bad {
        const char* query;
        uint64_t at;
    };
    for (const Bad& b : {Bad{"", 0}, Bad{"a", 0}, Bad{" $", 0}, Bad{"$ ", 1}, Bad{"$.", 2}, Bad{"$.1a", 2}, Bad{"$.k-1", 3},
                         Bad{"$[", 2}, Bad{"$[1", 3}, Bad{"$[01]", 2}, Bad{"$[-0]", 2}, Bad{"$[9007199254740992]", 2},
                         Bad{"$[1:2:3:4]", 7}, Bad{"$['a'", 5}, Bad{"$['a\\q']", 4}, Bad{"$['\\uD800']", 3}, Bad{"$['\\uDC00']", 3},
                         Bad{"$['a\\u12']", 4}, Bad{"$[?]", 3}, Bad{"$[?@ ==]", 7}, Bad{"$[?(@.a]", 7}, Bad{"$[?@.a == 01]", 10},
                         Bad{"$[?@.a == 1.]", 12}, Bad{"$[?@.a == 1e]", 12}, Bad{"$..", 3}, Bad{"$[?@ = 1]", 5}, Bad{"$.a\x01", 3}}) {
        auto p = json_path::parse(b.query);
        ASSERT_FALSE(p) << b.query;
        EXPECT_EQ(p.error().offset(), b.at) << b.query << ": " << p.error().message();
    }
    EXPECT_EQ(json_path::parse("$['a").error().code(), errc::unexpected_end);
    EXPECT_EQ(json_path::parse("$[\xC3]").error().message(), "offset 0: invalid UTF-8");
    // integers at I-JSON's bounds
    EXPECT_TRUE(json_path::parse("$[9007199254740991]"));
    EXPECT_TRUE(json_path::parse("$[-9007199254740991]"));
    EXPECT_EQ(selected("$[-9007199254740991:9007199254740991]", doc("[1,2]")), "[1,2]");
    // a surrogate pair, escapes in both quotes
    EXPECT_EQ(selected("$['\\uD83D\\uDE00']", doc(R"({"😀": 1})")), "[1]");
    EXPECT_EQ(selected("$[\"\\\"\"]", doc(R"({"\"": 1})")), "[1]");
    EXPECT_EQ(selected("$['\\'']", doc(R"({"'": 1})")), "[1]");
    EXPECT_FALSE(json_path::parse("$['\\\"']"));   // \" only inside double quotes
}

// match and search over I-Regexp (RFC 9485): '.' is no line break, the
// whole text for match, anywhere for search, a pattern that is not
// I-Regexp matches nothing
TEST(JsonPath_Tests, IRegexp) {
    json t = doc(R"(["abc", "a\nc", "xabcx", "a.c", "A", "é", "^$", "a-b"])");
    EXPECT_EQ(selected("$[?match(@, 'a.c')]", t), R"(["abc","a.c"])");
    EXPECT_EQ(selected("$[?search(@, 'a.c')]", t), R"(["abc","xabcx","a.c"])");
    EXPECT_EQ(selected("$[?match(@, 'a\\\\.c')]", t), R"(["a.c"])");
    EXPECT_EQ(selected("$[?match(@, '\\\\p{Lu}')]", t), R"(["A"])");
    EXPECT_EQ(selected("$[?match(@, '\\\\p{L}')]", t), R"(["A","é"])");
    EXPECT_EQ(selected("$[?match(@, '[^a-z]')]", t), R"(["A","é"])");
    EXPECT_EQ(selected("$[?match(@, '^$')]", t), R"(["^$"])");
    EXPECT_EQ(selected("$[?match(@, 'a-b')]", t), R"(["a-b"])");
    EXPECT_EQ(selected("$[?match(@, '[a-]+[b]')]", t), R"(["a-b"])");
    EXPECT_EQ(selected("$[?match(@, '(a|x)b?c')]", t), R"(["abc"])");
    EXPECT_EQ(selected("$[?match(@, 'x(abc){1,2}x')]", t), R"(["xabcx"])");
    // not I-Regexp: nothing matches
    for (const char* bad : {"(?:a)", "a{2", "[a", "\\\\d", "\\\\p{Xx}", "a**", "(a", "\\\\1"}) {
        std::string q = std::string("$[?search(@, '") + bad + "')]";
        EXPECT_EQ(selected(q.c_str(), t), "[]") << q;
    }
    // a pattern from the document, compiled when it runs
    json p = doc(R"({"p": "b+", "v": ["abbbc", "ac"]})");
    EXPECT_EQ(selected("$.v[?search(@, $.p)]", p), R"(["abbbc"])");
    EXPECT_EQ(selected("$.v[?search(@, $.none)]", p), "[]");
    EXPECT_EQ(selected("$.v[?search($.none, 'a')]", p), "[]");
}

TEST(JsonPath_Tests, TheObjects) {
    // the default query, a copy, a moved one, the text back
    json_path all;
    EXPECT_EQ(all.to_string(), "$");
    EXPECT_TRUE(all.singular());
    json v = doc(R"({"a": [1, 2]})");
    ASSERT_EQ(all.select(v).size(), 1u);
    EXPECT_EQ(all.select(v)[0], v);
    json_path q("$.a[*]");
    json_path copy = q;
    json_path moved = std::move(q);
    EXPECT_EQ(copy.select(v).size(), 2u);
    EXPECT_EQ(moved.select(v).size(), 2u);
    EXPECT_EQ(q.to_string(), "$.a[*]");   // a move copies the handle
    EXPECT_FALSE(moved.singular());
    EXPECT_TRUE(json_path("$.a[0]['b']").singular());
    EXPECT_FALSE(json_path("$..a").singular());
    EXPECT_FALSE(json_path("$.a[0,1]").singular());
    EXPECT_THROW(json_path("$["), sgcl::bad_expected_access<error>);
    // over values that are no container
    EXPECT_EQ(json_path("$.a").select(json(1)).size(), 0u);
    EXPECT_EQ(json_path("$[*]").select(json()).size(), 0u);
    EXPECT_EQ(json_path("$..*").select(json(string("s"))).size(), 0u);
    // json::query
    auto r = v.query("$.a[?@ > 1]");
    ASSERT_TRUE(r);
    ASSERT_EQ(r->size(), 1u);
    EXPECT_EQ((*r)[0], json(2));
    EXPECT_EQ(v.query("$[").error().code(), errc::syntax);
    // filters and parentheses of any depth (DESIGN 549): code over stacks
    // of its own, not the thread's (10 000 deep on a small stack:
    // depth_repairs.cpp)
    std::string deep = "$";
    for (int i = 0; i < 200; ++i) {
        deep += "[?@";
    }
    for (int i = 0; i < 200; ++i) {
        deep += "]";
    }
    EXPECT_TRUE(json_path::parse(string(deep)));
    std::string parens = "$[?";
    parens += std::string(500, '(');
    parens += "@";
    parens += std::string(500, ')');
    parens += "]";
    ASSERT_TRUE(json_path::parse(string(parens)));
    EXPECT_EQ(selected(parens.c_str(), v), "[[1,2]]");
}
