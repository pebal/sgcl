//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The repairs of the depth of recursion in the encodings (DESIGN 540,
// package P17, the audit's group d; .agent/review-code-encoding-text.md 6,
// 13, 14, 15, -text-rest.md 2, 3, -binary.md 14, 15): each test fails on the
// code before them, most of them by ending the process with a stack
// overflow on a thread of 512 KB of stack (macOS's for a thread other than
// the main one). Typed reads and writes through trees with their field
// lists on the heap past the first levels (json::as, json::stringify,
// xml::parse<T>, xml::stringify); a hashed set written at its depth (a
// cycle through sets ends) and once a level (not 2^depth with an indent);
// YAML's hash through aliases without recursion, and keys of keys hashed
// once; JSONPath's functions nested and its descendants walked without
// recursion, its results bounded; dotenv's defaults nested; the graph tools
// past depth 1000, then (DESIGN 545) 10 000 levels deep on a thread of
// 128 KB; protobuf's and plist's writers of deep values.
#include <tests/encoding/common.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/encoding/document_values.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/immutable/vector.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <sys/resource.h>

using namespace sgcl::encoding;
using namespace enc_test;
using small_stack::on_stack;

namespace {
    struct chain {
        int value = 0;
        sgcl::tracked_ptr<chain> next;

        void describe(field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    // A chain of n nodes, valued 0 .. n-1
    sgcl::tracked_ptr<chain> chain_of(size_t n) {
        sgcl::tracked_ptr<chain> head;
        for (size_t i = n; i-- > 0;) {
            sgcl::tracked_ptr<chain> c = sgcl::make_tracked<chain>();
            c->value = int(i);
            c->next = head;
            head = c;
        }
        return head;
    }

    size_t length_of(const chain& c) {
        size_t n = 1;
        for (auto p = c.next; p; p = p->next) {
            ++n;
        }
        return n;
    }

    // {"value":0,"next":{"value":1,"next":...null}}, n objects deep
    std::string chain_json(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "{\"value\":" + std::to_string(i) + ",\"next\":";
        }
        t += "null";
        t.append(n, '}');
        return t;
    }

    struct row {
        sgcl::vector<int> n;
        sgcl::map<string, int> e;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("e", e);
        }
    };

    struct linked {
        int id = 0;
        sgcl::set<sgcl::tracked_ptr<linked>> links;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("links", links);
        }
    };
}

// ---------------------------------------------------------------- typed values through trees (enc-text-rest 2)

// json::as of a tree 500 records deep, within max_depth 512, on a thread of
// 512 KB: a field_list of 2 KB on the stack at every level took it past its
// end at about 200 levels
TEST(DepthRepairs, JsonTreeOfA500DeepChainReadsAsATypeOnASmallStack) {
    auto tree = json::parse(sgcl::string(chain_json(500)));
    ASSERT_TRUE(tree) << tree.error().message();
    size_t length = 0;
    int last = -1;
    on_stack([&] {
        auto c = tree->as<chain>();
        ASSERT_TRUE(c) << c.error().message();
        length = length_of(*c);
        auto p = c->next;
        while (p && p->next) {
            p = p->next;
        }
        last = p ? p->value : -1;
    });
    EXPECT_EQ(length, 500u);
    EXPECT_EQ(last, 499);
    // past the limit: depth_limit, not a crash
    auto deep = json::parse(sgcl::string(chain_json(600)), [] {
        json::options o;
        o.max_depth = 1000;
        return o;
    }());
    ASSERT_TRUE(deep) << deep.error().message();
    on_stack([&] {
        auto c = deep->as<chain>();
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), errc::depth_limit);
    });
    // the first levels (on the stack) and the next (on the heap) alike
    for (size_t n : {1, 7, 8, 9, 16}) {
        auto t = json::parse(sgcl::string(chain_json(n)));
        ASSERT_TRUE(t);
        auto c = t->as<chain>();
        ASSERT_TRUE(c) << n;
        EXPECT_EQ(length_of(*c), n);
    }
}

// json::stringify of a chain 500 deep (the round trip of a server: the value
// json::parse<T> read, written back), compact and indented
TEST(DepthRepairs, JsonStringifyOfA500DeepChainOnASmallStack) {
    auto head = chain_of(500);
    sgcl::string compact, indented;
    on_stack([&] {
        auto c = json::stringify(*head);
        ASSERT_TRUE(c) << c.error().message();
        compact = *c;
        auto p = json::stringify(*head, json::pretty);
        ASSERT_TRUE(p) << p.error().message();
        indented = *p;
    });
    EXPECT_EQ(std::string(compact.as_string_view()), chain_json(500));
    auto back = json::parse<chain>(indented);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(length_of(*back), 500u);
    // a cycle: the depth's error, with its path
    sgcl::tracked_ptr<chain> loop = sgcl::make_tracked<chain>();
    loop->next = loop;
    on_stack([&] {
        auto c = json::stringify(*loop);
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), errc::unsupported_value);
        EXPECT_TRUE(c.error().path().as_string_view().starts_with("/next/next/next"));
    });
}

// xml::parse<T> and xml::stringify of the same chain 500 elements deep
TEST(DepthRepairs, XmlMappingOfA500DeepChainOnASmallStack) {
    std::string text = "<chain>";
    for (size_t i = 1; i < 500; ++i) {
        text += "<next><value>" + std::to_string(i) + "</value>";
    }
    for (size_t i = 1; i < 500; ++i) {
        text += "</next>";
    }
    text += "</chain>";
    size_t length = 0;
    sgcl::string written;
    on_stack([&] {
        auto c = xml::parse<chain>(sgcl::string(text));
        ASSERT_TRUE(c) << c.error().message();
        length = length_of(*c);
        auto w = xml::stringify(sgcl::string("chain"), *c);
        ASSERT_TRUE(w) << w.error().message();
        written = *w;
    });
    EXPECT_EQ(length, 500u);
    auto again = xml::parse<chain>(written);
    ASSERT_TRUE(again) << again.error().message();
    EXPECT_EQ(length_of(*again), 500u);
    EXPECT_EQ(again->next->next->value, 2);
    // a cycle: the mapping's depth, not a crash
    sgcl::tracked_ptr<chain> loop = sgcl::make_tracked<chain>();
    loop->next = loop;
    on_stack([&] {
        auto w = xml::stringify(sgcl::string("chain"), *loop);
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().code(), errc::unsupported_value);
    });
    // the first levels (on the stack) and the next (on the heap) alike
    for (size_t n : {1, 7, 8, 9, 16}) {
        auto h = chain_of(n);
        auto w = xml::stringify(sgcl::string("chain"), *h);
        ASSERT_TRUE(w);
        auto r = xml::parse<chain>(*w);
        ASSERT_TRUE(r) << n;
        EXPECT_EQ(length_of(*r), n);
    }
}

// ---------------------------------------------------------------- hashed sets (enc-text-rest 3)

// A cycle through sets: each set began a writer at depth 0, so the cycle was
// never found and the recursion ran to the end of the stack
TEST(DepthRepairs, JsonSetCycleIsUnsupportedValue) {
    sgcl::tracked_ptr<linked> a = sgcl::make_tracked<linked>();
    sgcl::tracked_ptr<linked> b = sgcl::make_tracked<linked>();
    a->id = 1;
    b->id = 2;
    a->links.insert(b);
    b->links.insert(a);
    for (const json::style* s : {&json::compact, &json::pretty}) {
        auto t = json::stringify(*a, *s);
        ASSERT_FALSE(t);
        EXPECT_EQ(t.error().code(), errc::unsupported_value);
        EXPECT_TRUE(t.error().path().as_string_view().starts_with("/links/0/links/0/links/0")) << t.error().path().as_string_view();
    }
    // with a set of several elements on the cycle, each written once a level
    // up to the failure (not m^depth)
    sgcl::tracked_ptr<linked> c = sgcl::make_tracked<linked>();
    c->id = 3;
    a->links.insert(c);
    c->links.insert(a);
    c->links.insert(b);
    b->links.insert(c);
    auto t = json::stringify(*a, json::pretty);
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), errc::unsupported_value);
    // against the clock no more (RULES, tests under load): against
    // the cycle of one element a set, the same failure; twice the elements
    // a level, where m^depth before (2^depth, the stack's end first)
    sgcl::tracked_ptr<linked> x = sgcl::make_tracked<linked>();
    sgcl::tracked_ptr<linked> y = sgcl::make_tracked<linked>();
    x->id = 1;
    y->id = 2;
    x->links.insert(y);
    y->links.insert(x);
    EXPECT_TIME_RATIO([&] { return json::stringify(*x, json::pretty).has_value(); },
                      [&] { return json::stringify(*a, json::pretty).has_value(); }, 10.0,
                      linearity::Options{.repeats = 3, .resolution = 1e-4});
}

// A chain of 40 sets of one element each, indented: each element was written
// twice a level (once for its key, once for the text), 2^40 writes
TEST(DepthRepairs, JsonNestedSetsIndentedInLinearTime) {
    auto nested = [](size_t n) {
        sgcl::tracked_ptr<linked> head = sgcl::make_tracked<linked>();
        sgcl::tracked_ptr<linked> at = head;
        for (size_t i = 1; i < n; ++i) {
            sgcl::tracked_ptr<linked> next = sgcl::make_tracked<linked>();
            next->id = int(i);
            at->links.insert(next);
            at = next;
        }
        return head;
    };
    const sgcl::tracked_ptr<linked> head = nested(40);
    const sgcl::string compact = json::stringify(*head).value();
    const sgcl::string indented = json::stringify(*head, json::pretty).value();
    const sgcl::string escaped = json::stringify(*head, json::style{2, true}).value();
    // Counted, not timed (RULES, tests under load). An indented chain of
    // n levels is quadratic text by the format: level i is indented 2i
    // spaces, 784 B at 8 levels and 10 189 at 31, and the writer is linear
    // in that text (0.75 instructions a byte of indentation, a chain of 248
    // vectors in Release). The work of a level
    // is checked on the compact form, 8 sets and 32. A set's elements are
    // written apart, ordered by their text and copied into the text around
    // them, so nested sets copy each byte once a level they lie in: the work
    // is O(n x depth), quadratic for a chain (on the coordinator's list for
    // an encoding package, DESIGN 1667), measured 5.73 in Release, 5.95 in
    // Debug, 5.78 and 5.92 under the address sanitizers of Homebrew clang
    // and Apple clang. The bound is a square's, 16: the
    // repair it guards against wrote each element twice a level, 2^24 times
    // the work at 32 levels against 8; lowered to 6 when the copies go. The
    // indented forms are checked against the compact form of the same 32
    // levels: 2.56 for both in Release, 2.40 in Debug, 2.45 and 2.39 under
    // the sanitizers;
    // at most 8, 2^32 times before. Formerly the three forms made one ratio
    // from 10 levels to 40 with a floor of 0.1 ms, which no call at these
    // sizes reaches in Release: there the ratio read 1.00 and checked
    // nothing; under the address sanitizer it read 6.01 to 6.10
    const linearity::Result level = linearity::measure(nested, [](const sgcl::tracked_ptr<linked>& h) { return json::stringify(*h).value().size(); },
                                                       linearity::Options{.n = 8, .max_ratio = 16, .max_n = 32});
    std::printf("nested sets, compact: %s\n", level.describe().c_str());
    EXPECT_TRUE(level.linear) << level.describe();
    const sgcl::tracked_ptr<linked> deep = nested(32);
    const linearity::Comparison laid = linearity::compare(
        [&] { return json::stringify(*deep).value().size(); },
        [&] { return json::stringify(*deep, json::pretty).value().size() + json::stringify(*deep, json::style{2, true}).value().size(); }, 8.0);
    std::printf("nested sets, indented against compact: %s\n", laid.describe().c_str());
    EXPECT_TRUE(laid.within) << laid.describe();
    // the same value in every layout
    EXPECT_EQ(json::parse(compact).value(), json::parse(indented).value());
    EXPECT_EQ(json::parse(compact).value(), json::parse(escaped).value());
    EXPECT_EQ(indented, escaped);   // nothing to escape here
}

// The layout of a set's elements written compact and laid out: as the
// writer lays out the same value written directly (an array of the same
// elements in the same order), with empty arrays and objects, strings
// holding the punctuation, escapes and '<', '>', '&'
TEST(DepthRepairs, JsonSetElementsLaidOutAsTheWriterWritesThem) {
    struct item {
        string name;
        sgcl::vector<int> numbers;
        sgcl::map<string, int> empty;
        sgcl::vector<int> none;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("numbers", numbers);
            f.add("empty", empty);
            f.add("none", none);
        }
    };
    struct holder {
        sgcl::set<string> words;

        void describe(field_list& f) {
            f.add("words", words);
        }
    };
    holder h;
    for (const char* w : {"b<&>", "a,b:{c}[d]", "q\"uo\\te", "z"}) {
        h.words.insert(string(w));
    }
    // sorted by the compact texts: "\"a,b...", "\"b<&>\"", "\"q\\\"uo...", "\"z\""
    EXPECT_EQ(json::stringify(h, json::pretty).value(),
              string("{\n  \"words\": [\n    \"a,b:{c}[d]\",\n    \"b<&>\",\n    \"q\\\"uo\\\\te\",\n    \"z\"\n  ]\n}"));
    EXPECT_EQ(json::stringify(h, json::style{0, true}).value(),
              string("{\"words\":[\"a,b:{c}[d]\",\"b\\u003c\\u0026\\u003e\",\"q\\\"uo\\\\te\",\"z\"]}"));
    EXPECT_EQ(json::stringify(h, json::style{3, true}).value(),
              string("{\n   \"words\": [\n      \"a,b:{c}[d]\",\n      \"b\\u003c\\u0026\\u003e\",\n      \"q\\\"uo\\\\te\",\n      \"z\"\n   ]\n}"));
    // records with arrays, empty ones, nested in a set inside an object:
    // the same text as the vector of the same elements in the same order
    struct records {
        sgcl::set<sgcl::tracked_ptr<row>> rows;

        void describe(field_list& f) {
            f.add("rows", rows);
        }
    };
    struct rows_as_vector {
        sgcl::vector<sgcl::tracked_ptr<row>> rows;

        void describe(field_list& f) {
            f.add("rows", rows);
        }
    };
    sgcl::tracked_ptr<row> none = sgcl::make_tracked<row>();
    sgcl::tracked_ptr<row> one = sgcl::make_tracked<row>();
    sgcl::tracked_ptr<row> two = sgcl::make_tracked<row>();
    one->n.push_back(1);
    two->n.push_back(1);
    two->n.push_back(2);
    two->e[string("k")] = 1;
    records r;
    r.rows.insert(none);
    r.rows.insert(two);
    r.rows.insert(one);
    rows_as_vector v;
    v.rows.push_back(two);    // {"n":[1,2]... < {"n":[1]... < {"n":[]...
    v.rows.push_back(one);
    v.rows.push_back(none);
    for (const json::style& s : {json::compact, json::pretty, json::style{4, true}}) {
        EXPECT_EQ(json::stringify(r, s).value(), json::stringify(v, s).value()) << int(s.indent);
    }
}

// An indented set's elements are laid out into the text, whose growth weighs
// its limit: laid out aside first, an element 400 records deep indented by
// 255 (60 MB of spaces) was made whole before the limit saw it, and a value
// of many such elements, or deeper ones, ran out of memory before the
// length_error of stringify
TEST(DepthRepairs, JsonIndentedSetElementsWeighTheTextLimit) {
    struct chains {
        sgcl::set<sgcl::tracked_ptr<chain>> s;

        void describe(field_list& f) {
            f.add("s", s);
        }
    };
    auto eight = [](size_t depth) {
        chains c;
        for (int i = 0; i < 8; ++i) {
            c.s.insert(chain_of(depth));
        }
        return c;
    };
    using sgcl::encoding::detail::JsonOut;
    {
        const chains c = eight(400);
        JsonOut out(255, false);
        out.limit(100000);
        sgcl::string path;
        (void)sgcl::encoding::detail::write_typed(out, c, json::style{255, false}, &path);   // stopped: too_long() says why
        EXPECT_TRUE(out.too_long());
        EXPECT_LE(out.text().size(), 100000u);
    }
    // stopped at the limit as growth, not against the clock (RULES,
    // tests under load): records 100 deep and 400 stop at 100 000 bytes,
    // the walk down to them linear (2-4 times the time, measured); laid out
    // whole before, 16 times the spaces (depth^2 · 255 / 2: 1.3 MB -> 20 MB
    // an element). Times under 0.1 ms count as 0.1 ms
    EXPECT_LINEAR(eight,
                  [](const chains& c) {
                      JsonOut out(255, false);
                      out.limit(100000);
                      sgcl::string path;
                      (void)sgcl::encoding::detail::write_typed(out, c, json::style{255, false}, &path);
                      return out.too_long();
                  },
                  linearity::Options{.n = 100, .max_n = 400, .resolution = 1e-4});
    // within the limit: the same text as before, an element laid out
    chains one;
    one.s.insert(chain_of(3));
    EXPECT_EQ(json::stringify(one, json::pretty).value(),
              sgcl::string("{\n  \"s\": [\n    {\n      \"value\": 0,\n      \"next\": {\n        \"value\": 1,\n        \"next\": {\n"
                           "          \"value\": 2,\n          \"next\": null\n        }\n      }\n    }\n  ]\n}"));
}

// ---------------------------------------------------------------- YAML's hash (enc-text 14, P16b's note)

// A key that is an alias of a mapping 30 000 levels deep (each anchor a
// mapping 100 deep around the alias before it): yaml::hash recursed through
// a mapping's members, 30 000 frames. The limits let it in: max_depth holds
// through aliases (30 001 levels), and the nodes the aliases bring weigh
// their depth (about 3·10^9 here)
TEST(DepthRepairs, YamlHashOfADeepAliasKeyOnASmallStack) {
    std::string t = "a0: &a0 x\n";
    for (int k = 1; k <= 300; ++k) {
        t += "a" + std::to_string(k) + ": &a" + std::to_string(k) + " ";
        for (int i = 0; i < 100; ++i) {
            t += "{k: ";
        }
        t += "*a" + std::to_string(k - 1);
        t.append(100, '}');
        t += "\n";
    }
    t += "? *a300\n: 1\n";
    yaml::options o;
    o.max_alias_nodes = size_t(-1);
    o.max_depth = 40000;
    bool ok = false;
    size_t members = 0;
    on_stack([&] {
        auto y = yaml::parse(sgcl::string(t), o);
        ASSERT_TRUE(y) << y.error().message();
        ok = true;
        members = y->size();
        // the hash of the deep key, alone and again
        auto key = (*y)[sgcl::string("a300")];
        EXPECT_EQ(key.hash(), key.hash());
        EXPECT_EQ(exact_int((*y)[key]), 1);
    });
    EXPECT_TRUE(ok);
    EXPECT_EQ(members, 302u);
}

// Keys that are mappings whose keys are mappings, d deep: each level hashed
// its whole key again (d·n); hashed once now, through the parse's memo
TEST(DepthRepairs, YamlKeysOfKeysHashedInLinearTime) {
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "{? ";
        }
        t += "x";
        for (size_t i = 0; i < n; ++i) {
            t += " : 1}";
        }
        return sgcl::string(t);
    };
    yaml::options o;
    o.max_depth = 1u << 20;
    auto small = yaml::parse(gen(3), o);
    ASSERT_TRUE(small) << small.error().message();
    EXPECT_EQ(*small, yaml::parse(sgcl::string("{? {? {? x : 1} : 1} : 1}")).value());
    // a key equal to another one found as such through the memo
    auto twice = yaml::parse(sgcl::string("{? {? {a: 1} : 1} : 1, ? {? {a: 1} : 1} : 2}"));
    ASSERT_FALSE(twice);
    EXPECT_EQ(twice.error().code(), errc::duplicate_key);
    yaml::options last;
    last.allow_duplicate_keys = true;
    auto kept = yaml::parse(sgcl::string("{? {? {a: 1} : 1} : 1, ? {? {a: 2} : 1} : 3, ? {? {a: 1} : 1} : 2}"), last);
    ASSERT_TRUE(kept) << kept.error().message();
    EXPECT_EQ(kept->size(), 2u);
    EXPECT_EQ(exact_int((*kept)[yaml::parse(sgcl::string("{? {a: 1} : 1}")).value()]), 2);
    EXPECT_EQ(exact_int((*kept)[yaml::parse(sgcl::string("{? {a: 2} : 1}")).value()]), 3);
    // the hash of the memo is the hash of the value
    auto deep = yaml::parse(gen(50), o).value();
    EXPECT_EQ(deep.hash(), yaml::parse(gen(50), o).value().hash());
    on_stack([&] {
        EXPECT_LINEAR(gen, [&](const sgcl::string& s) { return yaml::parse(s, o); }, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
    }, size_t(256) << 20);
}

// Equal values hash alike, whatever the order of a mapping's members and
// however the value was made (parsed, built, a tag on it or not)
TEST(DepthRepairs, YamlHashOfEqualValuesIsEqual) {
    auto y = [](const char* text) { return yaml::parse(sgcl::string(text)).value(); };
    EXPECT_EQ(y("[1, {a: [x, {b: 2}], c: 3}, []]").hash(), y("[1, {c: 3, a: [x, {b: 2}]}, []]").hash());
    EXPECT_NE(y("[1, 2]").hash(), y("[2, 1]").hash());
    EXPECT_NE(y("[[1], 2]").hash(), y("[1, [2]]").hash());
    EXPECT_NE(y("{a: [1]}").hash(), y("{a: [!t 1]}").hash());
    EXPECT_EQ(y("{}").hash(), y("{}").hash());
    EXPECT_NE(y("{}").hash(), y("[]").hash());
    EXPECT_EQ(y("0x10").hash(), y("16").hash());   // one integer
    sgcl::vector<yaml::member> ms;
    ms.push_back(yaml::member{yaml(sgcl::string("a")), yaml::sequence({yaml(int64_t(1))})});
    EXPECT_EQ(yaml::mapping(ms).hash(), y("{a: [1]}").hash());
}

// ---------------------------------------------------------------- JSONPath (enc-text 6, 15)

// length(length(...)) is well typed at any depth: 10 000 of them recursed
// through _operand and _function to the end of the stack, then were
// refused past 128; since DESIGN 549 a frame each on the parser's own
// stack, compiled and run at any depth
TEST(DepthRepairs, JsonPathFunctionsNestedAtAnyDepth) {
    auto nested = [](size_t n) {
        std::string q = "$[?";
        for (size_t i = 0; i < n; ++i) {
            q += "length(";
        }
        q += "@.a";
        q.append(n, ')');
        return sgcl::string(q + " == 1]");
    };
    on_stack([&] {
        auto deep = json_path::parse(nested(10000));
        ASSERT_TRUE(deep) << deep.error().message();
        EXPECT_EQ(deep->select(json::parse(sgcl::string("[{\"a\": 1}, {\"a\": 2}]")).value()).size(), 0u);   // length(1) is Nothing
        auto fine = json_path::parse(nested(100));
        ASSERT_TRUE(fine) << fine.error().message();
        EXPECT_EQ(fine->select(json::parse(sgcl::string("[{\"a\": 1}, {\"a\": 2}]")).value()).size(), 0u);
    });
    auto one = json_path::parse(nested(1)).value();
    EXPECT_EQ(one.select(json::parse(sgcl::string("[{\"a\": \"x\"}, {\"a\": \"xy\"}]")).value()).size(), 1u);
    EXPECT_EQ(json_path::parse(nested(127)).has_value(), true);
    EXPECT_EQ(json_path::parse(nested(128)).has_value(), true);
}

// $..* walks a value by its nesting: recursion as deep as the value, and a
// value of 100 000 arrays inside one another (parsed with a max_depth to
// match, or built by a program) is past any thread's stack
TEST(DepthRepairs, JsonPathDescendantsOfAVeryDeepValueOnASmallStack) {
    const size_t depth = 100000;
    json::options o;
    o.max_depth = uint32_t(depth + 1);
    auto deep = json::parse(sgcl::string(std::string(depth, '[') + std::string(depth, ']')), o);
    ASSERT_TRUE(deep) << deep.error().message();
    size_t found = 0;
    on_stack([&] {
        found = json_path::parse(sgcl::string("$..*")).value().select(*deep).size();
    });
    EXPECT_EQ(found, depth - 1);   // every array but the outermost
    // the order of RFC 9535: each node's children, then theirs, in order
    auto v = json::parse(sgcl::string("{\"a\": [1, {\"b\": 2}], \"c\": 3}")).value();
    auto nodes = json_path::parse(sgcl::string("$..*")).value().nodes(v);
    ASSERT_EQ(nodes.size(), 5u);
    EXPECT_EQ(nodes[0].path, sgcl::string("$['a']"));
    EXPECT_EQ(nodes[1].path, sgcl::string("$['c']"));
    EXPECT_EQ(nodes[2].path, sgcl::string("$['a'][0]"));
    EXPECT_EQ(nodes[3].path, sgcl::string("$['a'][1]"));
    EXPECT_EQ(nodes[4].path, sgcl::string("$['a'][1]['b']"));
    // a descendant segment with names, deep: each match in document order
    auto named = json::parse(sgcl::string("{\"x\": {\"x\": {\"x\": 1}}, \"y\": [{\"x\": 2}]}")).value();
    auto xs = json_path::parse(sgcl::string("$..x")).value().nodes(named);
    ASSERT_EQ(xs.size(), 4u);
    EXPECT_EQ(xs[0].path, sgcl::string("$['x']"));
    EXPECT_EQ(xs[1].path, sgcl::string("$['x']['x']"));
    EXPECT_EQ(xs[2].path, sgcl::string("$['x']['x']['x']"));
    EXPECT_EQ(xs[3].path, sgcl::string("$['y'][0]['x']"));
}

// ---------------------------------------------------------------- dotenv (enc-text 13)

// ${A:-${A:-...}} recursed once a level with four strings a frame
TEST(DepthRepairs, DotenvDefaultsNestedTooDeepAreDepthLimit) {
    auto nested = [](size_t n) {
        std::string t = "X=";
        for (size_t i = 0; i < n; ++i) {
            t += "${UNSET_P17_NAME:-";
        }
        t += "v";
        t.append(n, '}');
        return sgcl::string(t + "\n");
    };
    dotenv::options o;
    o.use_environment = false;
    on_stack([&] {
        auto deep = dotenv::parse(nested(100000), o);
        ASSERT_FALSE(deep);
        EXPECT_EQ(deep.error().code(), errc::depth_limit);
    });
    auto at = dotenv::parse(nested(32), o);
    ASSERT_TRUE(at) << at.error().message();
    EXPECT_EQ(at->get(sgcl::string("X")).value(), sgcl::string("v"));
    auto past = dotenv::parse(nested(33), o);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), errc::depth_limit);
    // side by side, not inside one another: no limit
    std::string wide = "X=";
    for (int i = 0; i < 100; ++i) {
        wide += "${UNSET_P17_NAME:-a}";
    }
    auto many = dotenv::parse(sgcl::string(wide + "\n"), o);
    ASSERT_TRUE(many) << many.error().message();
    EXPECT_EQ(many->get(sgcl::string("X")).value(), sgcl::string(std::string(100, 'a')));
}

// ---------------------------------------------------------------- graph tools (enc-binary 14; DESIGN 545, 546)

// The tools walk with an explicit stack now (DESIGN 545): a value of any
// depth on a thread of 128 KB (musl's default; macOS gives other threads
// 512 KB), bounded by memory alone. 10 000 levels of each shape that goes
// deep: a chain of pointers, records nested by value, a chain through sets.
namespace {
    // A tree held by value: a record a level, its children a vector of
    // itself, no pointer anywhere
    struct vtree {
        int32_t v = 0;
        sgcl::vector<vtree> kids;

        void describe(field_list& f) {
            f.add("v", v).max(1e9);
            f.add("kids", kids);
        }
    };

    // A chain n records deep by value, valued 0 .. n-1
    vtree vtree_of(size_t n) {
        vtree t;
        vtree* at = &t;
        for (size_t i = 1; i < n; ++i) {
            at->kids.push_back(vtree{});
            at = &at->kids[0];
            at->v = int32_t(i);
        }
        return t;
    }

    vtree& vtree_bottom(vtree& t) {
        vtree* at = &t;
        while (!at->kids.empty()) {
            at = &at->kids[0];
        }
        return *at;
    }

    // The levels emptied from the bottom up: a vector destroys its elements
    // by recursion, so a tree 10 000 deep by value is taken apart a level
    // at a time before it ends (the program's own type recurses, not the
    // tools)
    void dismantle(vtree& t) {
        std::vector<vtree*> levels;
        for (vtree* at = &t; at; at = at->kids.empty() ? nullptr : &at->kids[0]) {
            levels.push_back(at);
        }
        for (size_t i = levels.size(); i-- > 0;) {
            levels[i]->kids.clear();
        }
    }

    // A chain through sets, n nodes, the last one's id last_id
    sgcl::tracked_ptr<linked> linked_chain(int n, int last_id) {
        sgcl::tracked_ptr<linked> head = sgcl::make_tracked<linked>();
        sgcl::tracked_ptr<linked> at = head;
        for (int i = 1; i < n; ++i) {
            sgcl::tracked_ptr<linked> next = sgcl::make_tracked<linked>();
            next->id = i == n - 1 ? last_id : i;
            at->links.insert(next);
            at = next;
        }
        return head;
    }

    // An object, and a key that orders a set by the value its pointer leads to
    struct valued {
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct by_value_key {
        sgcl::tracked_ptr<valued> p;

        void describe(field_list& f) {
            f.add("p", p);
        }
    };

    struct by_value {
        bool operator()(const by_value_key& a, const by_value_key& b) const noexcept {
            return (a.p ? a.p->v : -1) < (b.p ? b.p->v : -1);
        }
    };

    struct ordered_holder {
        sgcl::sorted_set<by_value_key, by_value> keys;

        void describe(field_list& f) {
            f.add("keys", keys);
        }
    };

    // Sets inside a map, filled in place, and inside an immutable vector,
    // copied inside its call
    struct holders_of_sets {
        sgcl::map<string, ordered_holder> by_name;
        sgcl::immutable::vector<ordered_holder> frozen;

        void describe(field_list& f) {
            f.add("by_name", by_name);
            f.add("frozen", frozen);
        }
    };

    std::string text_of(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    constexpr size_t Deep = 10000;
    constexpr size_t SmallStack = 128 * 1024;
}

// A chain of 10 000 pointers: diff_fields and validate threw length_error
// past 1000 levels, deep_hash hashed 1000 of them (two lists differing at
// the end alike) and debug_string wrote "..." there
TEST(DepthRepairs, GraphToolsOfA10000DeepChainOnA128KBStack) {
    auto a = chain_of(Deep);
    auto b = chain_of(Deep);
    auto c = chain_of(Deep);
    sgcl::tracked_ptr<chain> last = c;
    while (last->next) {
        last = last->next;
    }
    last->value = -1;
    on_stack([&] {
        EXPECT_TRUE(deep_equal(*a, *b));
        EXPECT_FALSE(deep_equal(*a, *c));
        EXPECT_EQ(deep_hash(*a), deep_hash(*b));
        EXPECT_NE(deep_hash(*a), deep_hash(*c));
        EXPECT_TRUE(diff_fields(*a, *b).empty());
        auto changes = diff_fields(*a, *c);
        ASSERT_EQ(changes.size(), 1u);
        EXPECT_EQ(std::count(changes[0].path.as_string_view().begin(), changes[0].path.as_string_view().end(), '/'), std::ptrdiff_t(Deep));   // /next 9 999 times, /value
        EXPECT_TRUE(changes[0].path.as_string_view().ends_with("/next/value"));
        EXPECT_EQ(text_of(changes[0].after), "-1");
        EXPECT_TRUE(validate(*a).empty());
        const std::string text(debug_string(*c).as_string_view());
        EXPECT_EQ(text.find("..."), std::string::npos);
        EXPECT_NE(text.find("{value: -1, next: null}"), std::string::npos);
        chain copy = clone(*a);
        EXPECT_EQ(length_of(copy), Deep);
        EXPECT_TRUE(deep_equal(copy, *a));
    }, SmallStack);
}

// Records nested 10 000 deep by value: each tool threw length_error past
// 1000 levels (deep_hash and debug_string cut the value short there)
TEST(DepthRepairs, GraphToolsOfA10000DeepTreeByValueOnA128KBStack) {
    vtree a = vtree_of(Deep);
    vtree b = vtree_of(Deep);
    vtree c = vtree_of(Deep);
    vtree_bottom(c).v = int32_t(2e9);   // past its max(1e9)
    on_stack([&] {
        EXPECT_TRUE(deep_equal(a, b));
        EXPECT_FALSE(deep_equal(a, c));
        EXPECT_EQ(deep_hash(a), deep_hash(b));
        EXPECT_NE(deep_hash(a), deep_hash(c));
        EXPECT_TRUE(diff_fields(a, b).empty());
        auto changes = diff_fields(a, c);
        ASSERT_EQ(changes.size(), 1u);
        EXPECT_TRUE(changes[0].path.as_string_view().ends_with("/kids/0/v"));
        EXPECT_EQ(text_of(changes[0].after), "2000000000");
        EXPECT_TRUE(validate(a).empty());
        auto failures = validate(c);
        ASSERT_EQ(failures.size(), 1u);
        EXPECT_EQ(text_of(failures[0].path()), text_of(changes[0].path));
        const std::string text(debug_string(c).as_string_view());
        EXPECT_EQ(text.find("..."), std::string::npos);
        EXPECT_NE(text.find("{v: 2000000000, kids: []}"), std::string::npos);
        vtree copy = clone(a);
        EXPECT_TRUE(deep_equal(copy, a));
        EXPECT_EQ(vtree_bottom(copy).v, int32_t(Deep - 1));
        dismantle(copy);
    }, SmallStack);
    dismantle(a);
    dismantle(b);
    dismantle(c);
}

// A chain of 10 000 nodes through sets: deep_equal matches a set's elements
// by a tentative comparison each, and clone fills an element's objects
// before the set takes it; both recursed, and threw past 1000 levels
TEST(DepthRepairs, GraphToolsThrough10000DeepSetsOnA128KBStack) {
    auto a = linked_chain(int(Deep), int(Deep) - 1);
    auto b = linked_chain(int(Deep), int(Deep) - 1);
    auto c = linked_chain(int(Deep), -1);
    on_stack([&] {
        EXPECT_TRUE(deep_equal(*a, *b));
        EXPECT_FALSE(deep_equal(*a, *c));
        EXPECT_EQ(deep_hash(*a), deep_hash(*b));
        EXPECT_NE(deep_hash(*a), deep_hash(*c));
        EXPECT_TRUE(diff_fields(*a, *b).empty());
        auto changes = diff_fields(*a, *c);
        ASSERT_EQ(changes.size(), 1u);   // a set compared whole: its text before and after
        EXPECT_EQ(text_of(changes[0].path), "/links");
        EXPECT_NE(std::string(changes[0].after.as_string_view()).find("{id: -1, links: []}"), std::string::npos);
        EXPECT_TRUE(validate(*a).empty());
        const std::string text(debug_string(*c).as_string_view());
        EXPECT_EQ(text.find("..."), std::string::npos);
        EXPECT_NE(text.find("{id: -1, links: []}"), std::string::npos);
        sgcl::tracked_ptr<linked> copy = clone(a);
        EXPECT_TRUE(deep_equal(copy, a));
        EXPECT_NE(copy.get(), a.get());
    }, SmallStack);
}

// A list of 5000 nodes compared and copied, and a cycle of a thousand nodes
// equal to another of the same values (the objects a pointer leads to are
// compared and filled from a list, not by recursion)
TEST(DepthRepairs, GraphToolsOverALongListOnASmallStack) {
    auto head = chain_of(5000);
    bool equal = false, unequal = true;
    size_t copied = 0;
    on_stack([&] {
        chain copy = clone(*head);
        copied = length_of(copy);
        equal = deep_equal(*head, copy);
        // a difference at the 4000th node is found
        sgcl::tracked_ptr<chain> p = copy.next;
        for (int i = 1; i < 4000; ++i) {
            p = p->next;
        }
        p->value = -1;
        unequal = deep_equal(*head, copy);
    });
    EXPECT_EQ(copied, 5000u);
    EXPECT_TRUE(equal);
    EXPECT_FALSE(unequal);
    auto ring = [](int n) {
        auto h = chain_of(size_t(n));
        sgcl::tracked_ptr<chain> last = h;
        while (last->next) {
            last = last->next;
        }
        last->next = h;
        return h;
    };
    auto r1 = ring(1000), r2 = ring(1000);
    on_stack([&] {
        EXPECT_TRUE(deep_equal(*r1, *r2));
        chain c = clone(*r1);
        EXPECT_TRUE(deep_equal(c, *r1));
        // a cycle written once, marked where it closes
        const std::string text(debug_string(r1).as_string_view());
        EXPECT_EQ(text.rfind("#1=", 0), 0u);
        EXPECT_TRUE(text.ends_with("next: #1#}" + std::string(999, '}')));
    }, SmallStack);
    // the hash of the whole list: equal lists alike, the text whole
    chain copy = clone(*head);
    EXPECT_EQ(deep_hash(*head), deep_hash(copy));
    EXPECT_EQ(std::string(debug_string(*head).as_string_view()).find("..."), std::string::npos);
}

// A set that orders its elements by what their pointers lead to: an
// element's objects are whole when the set takes it (made inside the set's
// call, filled, the set read again), never filled after it was ordered
TEST(DepthRepairs, CloneOfASetOrderedByWhatItsPointersLeadTo) {
    ordered_holder h;
    for (int32_t i = 99; i >= 0; --i) {
        by_value_key k;
        k.p = sgcl::make_tracked<valued>();
        k.p->v = i * 3;
        h.keys.insert(k);
    }
    sgcl::vector<ordered_holder> many;   // the same in the elements of a vector, filled where they lie
    many.push_back(h);
    many.push_back(h);
    on_stack([&] {
        ordered_holder copy = clone(h);
        ASSERT_EQ(copy.keys.size(), 100u);
        int32_t expect = 0;
        for (const by_value_key& k : copy.keys) {
            ASSERT_TRUE(k.p);
            EXPECT_EQ(k.p->v, expect);
            expect += 3;
        }
        EXPECT_TRUE(deep_equal(copy, h));
        by_value_key probe;
        probe.p = sgcl::make_tracked<valued>();
        probe.p->v = 150;
        EXPECT_TRUE(copy.keys.contains(probe));   // found by the order the set keeps
        sgcl::vector<ordered_holder> both = clone(many);
        ASSERT_EQ(both.size(), 2u);
        EXPECT_TRUE(both[1].keys.contains(probe));
        EXPECT_EQ(both[0].keys.begin()->p, both[1].keys.begin()->p);   // shared in the copy as in the value
        EXPECT_TRUE(deep_equal(both, many));
    }, SmallStack);
}

// A map of sets, the objects of each set's elements made and filled before
// the set is read again; the same through an immutable vector, whose
// elements are copied inside its call: the vector read again once the
// objects its sets lead to are whole
TEST(DepthRepairs, CloneOfSetsInsideContainers) {
    ordered_holder h;
    for (int32_t i = 0; i < 20; ++i) {
        by_value_key k;
        k.p = sgcl::make_tracked<valued>();
        k.p->v = 20 - i;
        h.keys.insert(k);
    }
    holders_of_sets x;
    x.by_name.insert_or_assign(sgcl::string("a"), h);
    x.by_name.insert_or_assign(sgcl::string("b"), h);
    x.frozen = x.frozen.push_back(h).push_back(h);
    on_stack([&] {
        holders_of_sets copy = clone(x);
        EXPECT_TRUE(deep_equal(copy, x));
        for (const auto& [name, held] : copy.by_name) {
            ASSERT_EQ(held.keys.size(), 20u);
            EXPECT_EQ(held.keys.begin()->p->v, 1);
        }
        ASSERT_EQ(copy.frozen.size(), 2u);
        for (const ordered_holder& held : copy.frozen) {
            ASSERT_EQ(held.keys.size(), 20u);
            EXPECT_EQ(held.keys.begin()->p->v, 1);
            EXPECT_EQ(std::prev(held.keys.end())->p->v, 20);
        }
        EXPECT_EQ(copy.by_name[sgcl::string("a")].keys.begin()->p, copy.frozen[0].keys.begin()->p);   // one object in the copy as in the value
    }, SmallStack);
}

// ---------------------------------------------------------------- graph tools: the review of the walk (DESIGN 545)

namespace {
    size_t peak_rss() {
        rusage u {};
        getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
        return size_t(u.ru_maxrss);          // bytes
#else
        return size_t(u.ru_maxrss) * 1024;   // KiB
#endif
    }

    // In a child process (a death test's: the test run again from its start,
    // alone), f, and the resident memory grown by less than `most` over the
    // call: the child exits 0 when f returns true within it
    template<class F>
    [[noreturn]] void bounded_child(size_t most, const F& f) {
        const size_t before = peak_rss();
        const bool ok = f();
        const size_t grew = peak_rss() - before;
        if (grew >= most) {
            std::fprintf(stderr, "grew by %zu bytes\n", grew);
        }
        std::_Exit(ok && grew < most ? 0 : 1);
    }

    // A tree held by value through a set of itself, ordered by its value
    struct stree {
        int32_t v = 0;
        sgcl::sorted_set<stree> kids;

        bool operator<(const stree& o) const noexcept {
            return v < o.v;
        }

        void describe(field_list& f) {
            f.add("v", v);
            f.add("kids", kids);
        }
    };

    // A set ordered by an object two pointers away, its comparator
    // counting the elements it saw with nothing there
    struct inner_value {
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct outer_value {
        sgcl::tracked_ptr<inner_value> in;

        void describe(field_list& f) {
            f.add("in", in);
        }
    };

    struct deep_key {
        sgcl::tracked_ptr<outer_value> p;

        void describe(field_list& f) {
            f.add("p", p);
        }
    };

    struct by_inner {
        inline static int empty_seen = 0;

        bool operator()(const deep_key& a, const deep_key& b) const noexcept {
            if (!a.p || !a.p->in || !b.p || !b.p->in) {
                ++empty_seen;
                return false;
            }
            return a.p->in->v < b.p->in->v;
        }
    };

    struct deep_holder {
        sgcl::sorted_set<deep_key, by_inner> keys;

        void describe(field_list& f) {
            f.add("keys", keys);
        }
    };

    // The objects of a set's keys reached first through a vector
    struct shared_first {
        sgcl::vector<sgcl::tracked_ptr<valued>> first;
        sgcl::sorted_set<by_value_key, by_value> keys;

        void describe(field_list& f) {
            f.add("first", first);
            f.add("keys", keys);
        }
    };
}

// diff_fields and validate kept their whole path in each level: a chain of
// 20 000 grew to about 1.2 GB (validate) and 350 MB (diff_fields). The path
// is one buffer now, a level its end in it: the walk grows by a few MB
TEST(DepthRepairs, GraphToolsKeepAPathOnceForAllLevels) {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    GTEST_SKIP() << "a sanitizer's shadow memory counts in the resident memory measured";
#endif
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(bounded_child(size_t(96) << 20, [] {
        auto a = chain_of(20000);
        auto b = chain_of(20000);
        sgcl::tracked_ptr<chain> last = b;
        while (last->next) {
            last = last->next;
        }
        last->value = -1;
        return diff_fields(*a, *b).size() == 1 && validate(*a).empty() && debug_string(*a).size() > 20000;
    }), ::testing::ExitedWithCode(0), "");
}

// Trees held by value through sets of themselves, 10 000 deep: clone read
// each set's elements inside the set's own call, a call a level (past a
// thread's stack at about 3 000 on 512 KB). The elements are made in a block
// of their own now, filled there a frame a level, then moved into the set.
// Both trees are destroyed on the small stack too: a set's elements past the
// nesting depth go to the thread's work list (DESIGN 584; the destruction
// recursed a level a set before, 3.8 MB of the main thread's stack under
// TSan, past its shadow stack)
TEST(DepthRepairs, CloneOfTreesThroughSetsByValueOnA128KBStack) {
    on_stack([&] {
        stree t;
        for (int32_t i = 0; i < int32_t(Deep); ++i) {
            stree up;
            up.v = i;
            up.kids.insert(std::move(t));
            t = std::move(up);
        }
        stree c = clone(t);
        EXPECT_TRUE(deep_equal(c, t));
        EXPECT_EQ(deep_hash(c), deep_hash(t));
        EXPECT_EQ(c.v, int32_t(Deep) - 1);
        size_t depth = 0;
        for (const stree* at = &c; !at->kids.empty(); at = &*at->kids.begin()) {
            ++depth;
        }
        EXPECT_EQ(depth, Deep);
    }, SmallStack);
}

// A set's comparator saw its elements' objects before they were filled
// (the first read put default objects into it, then it was read again)
TEST(DepthRepairs, CloneOfASetShowsItsComparatorWholeElementsOnly) {
    deep_holder h;
    for (int32_t i = 0; i < 3; ++i) {
        deep_key k;
        k.p = sgcl::make_tracked<outer_value>();
        k.p->in = sgcl::make_tracked<inner_value>();
        k.p->in->v = i;
        h.keys.insert(k);
    }
    by_inner::empty_seen = 0;
    deep_holder copy = clone(h);
    EXPECT_EQ(by_inner::empty_seen, 0);
    EXPECT_EQ(copy.keys.size(), 3u);
    EXPECT_TRUE(deep_equal(copy, h));
}

// An object reached first through another field waited, made and empty,
// when a set ordered by it took it: its elements all equal to one another,
// five became one
TEST(DepthRepairs, CloneOfASetFillsTheObjectsMadeBeforeIt) {
    shared_first h;
    for (int32_t i = 0; i < 5; ++i) {
        by_value_key k;
        k.p = sgcl::make_tracked<valued>();
        k.p->v = i;
        h.keys.insert(k);
        h.first.push_back(k.p);
    }
    shared_first copy = clone(h);
    ASSERT_EQ(copy.keys.size(), 5u);
    int32_t expect = 0;
    for (const by_value_key& k : copy.keys) {
        EXPECT_EQ(k.p->v, expect++);
    }
    EXPECT_EQ(copy.first[3], copy.keys.find(by_value_key{copy.first[3]})->p);   // one object, shared as in the value
    EXPECT_TRUE(deep_equal(copy, h));
}

namespace {
    // Map keys whose text reads back as another key: "k1" is the key 2
    struct shifted {
        int32_t v = 0;

        sgcl::string to_text() const {
            return sgcl::string("k" + std::to_string(v));
        }

        static sgcl::optional<shifted> from_text(const sgcl::string& s) {
            return shifted{std::stoi(std::string(s.as_string_view().substr(1))) + 1};
        }

        bool operator<(const shifted& o) const noexcept {
            return v < o.v;
        }

        bool operator==(const shifted& o) const noexcept {
            return v == o.v;
        }
    };

    struct shifted_hash {
        size_t operator()(const shifted& k) const noexcept {
            return std::hash<int32_t>()(k.v);
        }
    };

    // Map keys of one text: every key reads back as the key 0
    struct merged {
        int32_t v = 0;

        sgcl::string to_text() const {
            return sgcl::string("same");
        }

        static sgcl::optional<merged> from_text(const sgcl::string&) {
            return merged{0};
        }

        bool operator<(const merged& o) const noexcept {
            return v < o.v;
        }
    };

    struct labelled {
        int32_t n = 0;
        sgcl::string label;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("label", label);
        }
    };

    struct keyed_maps {
        sgcl::sorted_map<shifted, labelled> sorted;
        sgcl::map<shifted, labelled, shifted_hash> hashed;
        sgcl::sorted_map<merged, labelled> one_text;

        void describe(field_list& f) {
            f.add("sorted", sorted);
            f.add("hashed", hashed);
            f.add("one_text", one_text);
        }
    };
}

// A map's values of records were filled after the map was read, matched to
// their keys by the keys' texts: a key whose text reads back as another key
// left its value default, and of two keys of one text the copy kept the
// first value. The values are made in a block and moved in under the keys as
// they are read now, which is what a read of the map does (and the clone of
// a map did before): the key the text reads as, with the value of the key
// written, the later of two keys of one text in place of the earlier
TEST(DepthRepairs, CloneOfMapsPutsEachValueUnderTheKeyItsTextReadsAs) {
    keyed_maps m;
    for (int32_t i = 1; i <= 3; ++i) {
        m.sorted.insert_or_assign(shifted{i}, labelled{i * 10, sgcl::string("v" + std::to_string(i))});
        m.hashed.insert_or_assign(shifted{i}, labelled{i * 10, sgcl::string("v" + std::to_string(i))});
    }
    m.one_text.insert_or_assign(merged{1}, labelled{10, sgcl::string("first")});
    m.one_text.insert_or_assign(merged{2}, labelled{20, sgcl::string("last")});
    keyed_maps copy = clone(m);
    ASSERT_EQ(copy.sorted.size(), 3u);
    ASSERT_EQ(copy.hashed.size(), 3u);
    for (int32_t i = 1; i <= 3; ++i) {
        // "k<i>" reads as the key i + 1, which takes the value of the key i
        EXPECT_EQ(copy.sorted.at(shifted{i + 1}).n, i * 10);
        EXPECT_EQ(text_of(copy.sorted.at(shifted{i + 1}).label), "v" + std::to_string(i));
        EXPECT_EQ(copy.hashed.at(shifted{i + 1}).n, i * 10);
        EXPECT_EQ(text_of(copy.hashed.at(shifted{i + 1}).label), "v" + std::to_string(i));
    }
    // both keys read as the key 0: the one read last (the key 2, in the
    // sorted map's order) gives the value
    ASSERT_EQ(copy.one_text.size(), 1u);
    EXPECT_EQ(copy.one_text.at(merged{0}).n, 20);
    EXPECT_EQ(text_of(copy.one_text.at(merged{0}).label), "last");
}

// ---------------------------------------------------------------- CBOR of object graphs

// The field lists of records past the first levels on the heap: a chain of
// 300 links written and read on a thread of 512 KB
TEST(DepthRepairs, CborGraphOfALongChainOnASmallStack) {
    auto head = chain_of(300);
    on_stack([&] {
        auto bytes = cbor::encode(head);
        ASSERT_TRUE(bytes) << bytes.error().message();
        cbor::options o;
        o.max_depth = 1000;
        auto back = cbor::decode<sgcl::tracked_ptr<chain>>(*bytes, o);
        ASSERT_TRUE(back) << back.error().message();
        EXPECT_EQ(length_of(**back), 300u);
        EXPECT_TRUE(deep_equal(**back, *head));
    });
}

// ---------------------------------------------------------------- protobuf (enc-binary 15)

namespace {
    struct pb_node {
        int32_t v = 0;
        sgcl::tracked_ptr<pb_node> next;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("next", next).number(2);
        }
    };

    // numbered out of order: written through the sorting of the fields
    struct pb_backwards {
        sgcl::tracked_ptr<pb_backwards> next;
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("next", next).number(2);
            f.add("v", v).number(1);
        }
    };

    template<class T>
    sgcl::tracked_ptr<T> pb_chain(size_t n) {
        sgcl::tracked_ptr<T> head;
        for (size_t i = n; i-- > 0;) {
            sgcl::tracked_ptr<T> c = sgcl::make_tracked<T>();
            c->v = int32_t(i + 1);
            c->next = head;
            head = c;
        }
        return head;
    }
}

// A cycle of tracked_ptr, and a chain past what a stack holds: encode and
// to_json recursed to the end of the stack
TEST(DepthRepairs, ProtobufWritersBoundTheNesting) {
    sgcl::tracked_ptr<pb_node> a = sgcl::make_tracked<pb_node>();
    sgcl::tracked_ptr<pb_node> b = sgcl::make_tracked<pb_node>();
    a->next = b;
    b->next = a;
    EXPECT_THROW(protobuf::encode(*a), std::invalid_argument);
    EXPECT_THROW(protobuf::to_json(*a), std::invalid_argument);
    // 128 messages inside one another: written on a thread of 512 KB, and
    // read back with a max_depth to match (100 by default refuses them)
    on_stack([&] {
        for (int sorted = 0; sorted < 2; ++sorted) {
            vector<byte> bytes = sorted ? protobuf::encode(*pb_chain<pb_node>(128)) : protobuf::encode(*pb_chain<pb_backwards>(128));
            EXPECT_FALSE(bytes.empty());
            json j = sorted ? protobuf::to_json(*pb_chain<pb_node>(128)) : protobuf::to_json(*pb_chain<pb_backwards>(128));
            EXPECT_TRUE(j.is_object());
        }
        auto bytes = protobuf::encode(*pb_chain<pb_node>(128));
        auto refused = protobuf::decode<pb_node>(bytes);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), errc::depth_limit);
        protobuf::options o;
        o.max_depth = 200;
        auto back = protobuf::decode<pb_node>(bytes, o);
        ASSERT_TRUE(back) << back.error().message();
        size_t n = 1;
        for (auto p = back->next; p; p = p->next) {
            ++n;
        }
        EXPECT_EQ(n, 128u);
    });
    EXPECT_THROW(protobuf::encode(*pb_chain<pb_node>(129)), std::invalid_argument);
    EXPECT_THROW(protobuf::to_json(*pb_chain<pb_node>(129)), std::invalid_argument);
    // a short chain, its fields out of order: as before
    auto two = pb_chain<pb_backwards>(2);
    auto again = protobuf::decode<pb_node>(protobuf::encode(*two));
    ASSERT_TRUE(again);
    EXPECT_EQ(again->v, 1);
    EXPECT_EQ(again->next->v, 2);
}

// ---------------------------------------------------------------- protobuf's four walks (DESIGN 1227)

namespace {
    // The shapes that took the most stack a level (the probe of DESIGN
    // 1227): a repeated field of messages, the tree of tests/encoding/protobuf
    struct pb_tree {
        string label;
        vector<sgcl::tracked_ptr<pb_tree>> kids;

        void describe(field_list& f) {
            f.add("label", label).number(1);
            f.add("kids", kids).number(2);
        }
    };

    // the same, the kids held by value: read in place, a level at a time
    struct pb_tree_value {
        string label;
        vector<pb_tree_value> kids;

        void describe(field_list& f) {
            f.add("label", label).number(1);
            f.add("kids", kids).number(2);
        }
    };

    // a map whose values are messages
    struct pb_mapped {
        int32_t v = 0;
        sgcl::map<int64_t, sgcl::tracked_ptr<pb_mapped>> m;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("m", m).number(2);
        }
    };

    // n messages inside one another, of each shape
    template<class T>
    T pb_deep(size_t n);

    template<>
    pb_tree pb_deep<pb_tree>(size_t n) {
        sgcl::tracked_ptr<pb_tree> inner;
        for (size_t i = n; i-- > 1;) {
            sgcl::tracked_ptr<pb_tree> t = sgcl::make_tracked<pb_tree>();
            t->label = "k";
            if (inner) {
                t->kids.push_back(inner);
            }
            inner = t;
        }
        pb_tree top;
        top.label = "k";
        if (inner) {
            top.kids.push_back(inner);
        }
        return top;
    }

    template<>
    pb_tree_value pb_deep<pb_tree_value>(size_t n) {
        pb_tree_value top;
        top.label = "k";
        pb_tree_value* at = &top;
        for (size_t i = 1; i < n; ++i) {
            at->kids.push_back(pb_tree_value{});
            at = &at->kids[0];
            at->label = "k";
        }
        return top;
    }

    template<>
    pb_mapped pb_deep<pb_mapped>(size_t n) {
        sgcl::tracked_ptr<pb_mapped> inner;
        for (size_t i = n; i-- > 1;) {
            sgcl::tracked_ptr<pb_mapped> t = sgcl::make_tracked<pb_mapped>();
            t->v = 1;
            if (inner) {
                t->m[7] = inner;
            }
            inner = t;
        }
        pb_mapped top;
        top.v = 1;
        if (inner) {
            top.m[7] = inner;
        }
        return top;
    }

    template<>
    pb_node pb_deep<pb_node>(size_t n) {
        return *pb_chain<pb_node>(n);
    }

    template<>
    pb_backwards pb_deep<pb_backwards>(size_t n) {
        return *pb_chain<pb_backwards>(n);
    }

    // The wire format by hand: n messages of a shape inside one another,
    // past what a writer writes (128)
    void pb_varint(std::string& out, uint64_t v) {
        while (v >= 0x80) {
            out += char(uint8_t(v) | 0x80);
            v >>= 7;
        }
        out += char(v);
    }

    std::string pb_field(uint32_t number, const std::string& body) {
        std::string out;
        pb_varint(out, uint64_t(number) << 3 | 2);
        pb_varint(out, body.size());
        out += body;
        return out;
    }

    // {v = 1; next = {...}} (pb_node), or {v = 1; m = {7: {...}}} (pb_mapped)
    std::vector<byte> pb_wire(size_t n, bool mapped) {
        std::string inner = "\x08\x01";
        for (size_t i = 1; i < n; ++i) {
            if (mapped) {
                inner = std::string("\x08\x01", 2) + pb_field(2, std::string("\x08\x07", 2) + pb_field(2, inner));
            } else {
                inner = std::string("\x08\x01", 2) + pb_field(2, inner);
            }
        }
        std::vector<byte> out(inner.size());
        for (size_t i = 0; i < inner.size(); ++i) {
            out[i] = byte(uint8_t(inner[i]));
        }
        return out;
    }

    // The JSON of n messages of a shape inside one another
    std::string pb_json_text(size_t n, int shape) {
        static const char* const open[] = {R"({"v":1,"next":)", R"({"label":"k","kids":[)", R"({"v":1,"m":{"7":)"};
        static const char* const last[] = {R"({"v":1})", R"({"label":"k"})", R"({"v":1})"};
        static const char* const close[] = {"}", "]}", "}}"};
        std::string t;
        for (size_t i = 1; i < n; ++i) {
            t += open[shape];
        }
        t += last[shape];
        for (size_t i = 1; i < n; ++i) {
            t += close[shape];
        }
        return t;
    }

    // A write through maps on a small stack (DESIGN 1502: a map's entries are
    // written inside its own iteration, by calls, behind a check of the stack
    // left): an optimized build writes all 128 messages on 128 KB; a build
    // with assertions or a sanitizer, whose calls take more stack and whose
    // check keeps more of it, may refuse them with the check's own words
    template<class F>
    void pb_written_or_refused_by_the_stack(F&& write) {
        try {
            write();
        } catch (const std::invalid_argument& e) {
#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN)
            ADD_FAILURE() << "refused in an optimized build: " << e.what();
#else
            EXPECT_NE(std::string(e.what()).find("messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)"), std::string::npos) << e.what();
#endif
        }
    }

    template<class T>
    void pb_writers_at_the_limit() {
        // 128 messages written; 129 refused, the stack untouched by it
        const T deep = pb_deep<T>(128);
        const auto write = [&] {
            const vector<byte> bytes = protobuf::encode(deep);
            EXPECT_FALSE(bytes.empty());
        };
        const auto write_json = [&] {
            const json j = protobuf::to_json(deep);
            EXPECT_TRUE(j.is_object());
        };
        if constexpr (std::is_same_v<T, pb_mapped>) {
            pb_written_or_refused_by_the_stack(write);
            pb_written_or_refused_by_the_stack(write_json);
        } else {
            write();
            write_json();
        }
        const T past = pb_deep<T>(129);
        EXPECT_THROW((void)protobuf::encode(past), std::invalid_argument);
        EXPECT_THROW((void)protobuf::to_json(past), std::invalid_argument);
    }

    // A read through a vector of messages by value (DESIGN 1502, round 1: its
    // elements are read one at a time inside read_elements, by calls, behind
    // the readers' net of the stack left): read whole, or refused by the net
    // with its own words, never a crash; on 128 KB an optimized build refuses
    // 101 such messages, 256 KB reads them
    // (DepthRepairs.ProtobufReadersThroughListsOnASmallStack)
    template<class E>
    bool pb_read_or_refused_by_the_stack(const E& read) {
        if (read) {
            return true;
        }
        EXPECT_EQ(read.error().code(), errc::depth_limit) << read.error().message();
        EXPECT_NE(read.error().message().as_string_view().find("messages nested too deep for the stack left"), std::string_view::npos) << read.error().message();
        return false;
    }

    // decode: max_depth messages inside the outer one read (`at`, written on
    // the test's own stack), one more refused (`past`)
    template<class T>
    void pb_readers_at_the_limit(const vector<byte>& at, const vector<byte>& past) {
        auto read = protobuf::decode<T>(at);
        if constexpr (std::is_same_v<T, pb_tree_value>) {
            if (!pb_read_or_refused_by_the_stack(read)) {
                return;
            }
        }
        ASSERT_TRUE(read) << read.error().message();
        if constexpr (std::is_same_v<T, pb_mapped>) {
            pb_written_or_refused_by_the_stack([&] { EXPECT_EQ(protobuf::encode(*read), at); });
        } else {
            EXPECT_EQ(protobuf::encode(*read), at);
        }
        auto refused = protobuf::decode<T>(past);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), errc::depth_limit);
    }

    template<class T>
    std::pair<vector<byte>, vector<byte>> pb_limit_wires(size_t max_depth) {
        return {protobuf::encode(pb_deep<T>(max_depth + 1)), protobuf::encode(pb_deep<T>(max_depth + 2))};
    }
}

// The four walks of protobuf at their limits on a thread of 128 KB (DESIGN
// 546 point 3), with the shapes that took the most stack a level: a chain of
// tracked_ptr (its fields in order and out of order), a repeated field of
// messages (held by tracked_ptr and by value; the readers read the one by
// value by calls behind the net of the stack left since DESIGN 1502, round
// 1, so it is read or refused by the net) and a map whose values are
// messages. Before DESIGN 1227 the writers' map shape crashed this thread in
// an optimized build at 128 and 129 messages
TEST(DepthRepairs, ProtobufWritersAtTheirLimitOnASmallStack) {
    on_stack([&] {
        pb_writers_at_the_limit<pb_node>();
        pb_writers_at_the_limit<pb_backwards>();
        pb_writers_at_the_limit<pb_tree>();
        pb_writers_at_the_limit<pb_tree_value>();
        pb_writers_at_the_limit<pb_mapped>();
    }, 128 * 1024);
}

// decode at the default max_depth (100): before DESIGN 1227 it recursed at
// 2.8 KB a level with assertions and crashed this thread at 46 messages
TEST(DepthRepairs, ProtobufDecodeAtItsLimitOnASmallStack) {
    const auto node = pb_limit_wires<pb_node>(100);
    const auto tree = pb_limit_wires<pb_tree>(100);
    const auto tree_value = pb_limit_wires<pb_tree_value>(100);
    const auto mapped = pb_limit_wires<pb_mapped>(100);
    on_stack([&] {
        pb_readers_at_the_limit<pb_node>(node.first, node.second);
        pb_readers_at_the_limit<pb_tree>(tree.first, tree.second);
        pb_readers_at_the_limit<pb_tree_value>(tree_value.first, tree_value.second);
        pb_readers_at_the_limit<pb_mapped>(mapped.first, mapped.second);
    }, 128 * 1024);
}

// from_json: 100 messages inside the outer one, one more refused; before
// DESIGN 1227 it recursed at 5.3 KB a level with assertions, past this
// thread (and past 512 KB at 98 to 101 messages)
TEST(DepthRepairs, ProtobufFromJsonAtItsLimitOnASmallStack) {
    on_stack([&] {
        for (int shape = 0; shape < 3; ++shape) {
            for (size_t n : {size_t(101), size_t(102)}) {
                const json j = json::parse(pb_json_text(n, shape)).value();
                bool ok = false;
                errc code{};
                if (shape == 0) {
                    auto r = protobuf::from_json<pb_node>(j);
                    ok = bool(r);
                    code = ok ? errc{} : r.error().code();
                    if (ok) {
                        EXPECT_EQ(protobuf::to_json(*r), j);
                    }
                } else if (shape == 1) {
                    auto r = protobuf::from_json<pb_tree>(j);
                    ok = bool(r);
                    code = ok ? errc{} : r.error().code();
                    auto v = protobuf::from_json<pb_tree_value>(j);
                    if (n == 102) {
                        EXPECT_FALSE(v);
                    } else if (pb_read_or_refused_by_the_stack(v)) {
                        EXPECT_EQ(protobuf::to_json(*v), j);
                    }
                    if (ok) {
                        EXPECT_EQ(protobuf::to_json(*r), j);
                    }
                } else {
                    auto r = protobuf::from_json<pb_mapped>(j);
                    ok = bool(r);
                    code = ok ? errc{} : r.error().code();
                    if (ok) {
                        pb_written_or_refused_by_the_stack([&] { EXPECT_EQ(protobuf::to_json(*r), j); });
                    }
                }
                EXPECT_EQ(ok, n == 101) << "shape " << shape << ", " << n << " messages";
                if (!ok) {
                    EXPECT_EQ(code, errc::depth_limit);
                }
            }
        }
    }, 128 * 1024);
}

// decode with max_depth raised past what any stack holds frames for: 2 000
// messages inside one another, a chain and a map's values, on 128 KB; before
// DESIGN 1227 the recursion ended the process in every build
TEST(DepthRepairs, ProtobufDecodesPastAnyStackWithMaxDepthRaised) {
    const std::vector<byte> chain = pb_wire(2000, false);
    const std::vector<byte> mapped = pb_wire(2000, true);
    on_stack([&] {
        protobuf::options o;
        o.max_depth = 1999;   // the messages inside the outer one
        auto a = protobuf::decode<pb_node>(chain, o);
        ASSERT_TRUE(a) << a.error().message();
        size_t n = 1;
        for (auto p = a->next; p; p = p->next) {
            ++n;
        }
        EXPECT_EQ(n, 2000u);
        auto b = protobuf::decode<pb_mapped>(mapped, o);
        ASSERT_TRUE(b) << b.error().message();
        n = 1;
        for (const pb_mapped* p = &*b; !p->m.empty(); p = &*p->m.begin()->second) {
            EXPECT_EQ(p->m.size(), 1u);
            ++n;
        }
        EXPECT_EQ(n, 2000u);
        // one past max_depth refused, by the same error as before
        o.max_depth = 1998;
        auto past = protobuf::decode<pb_node>(chain, o);
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().code(), errc::depth_limit);
    }, 128 * 1024);
}

namespace {
    // A level of each container in turn, neither the message's last field:
    // read in their places InPlace deep, a map's values inside read_entries'
    // call with any frame they open run there, the rest by frames
    struct pb_mix {
        int32_t v = 0;
        vector<sgcl::tracked_ptr<pb_mix>> kids;   // by pointer: 2 000 levels by value would be destroyed by a recursion
        sgcl::sorted_map<int64_t, sgcl::tracked_ptr<pb_mix>> m;
        int32_t w = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2);
            f.add("m", m).number(3);
            f.add("w", w).number(4);
        }
    };

    // n levels: {v = 1; kids = [...]; w = 2} and {v = 1; m = {7: ...}; w = 2}
    // in turn, the innermost {v = 1}
    std::vector<byte> pb_mix_wire(size_t n) {
        std::string inner = "\x08\x01";
        for (size_t i = 1; i < n; ++i) {
            const std::string kid = i % 2 ? pb_field(2, inner) : pb_field(3, std::string("\x08\x07", 2) + pb_field(2, inner));
            inner = std::string("\x08\x01", 2) + kid + std::string("\x20\x02", 2);
        }
        std::vector<byte> out(inner.size());
        for (size_t i = 0; i < inner.size(); ++i) {
            out[i] = byte(uint8_t(inner[i]));
        }
        return out;
    }
}

// decode of 2 000 levels through a repeated field and a map in turn, on 128 KB
// (DESIGN 1227, round 2: what is read in place takes stack up to InPlace
// levels, never more)
TEST(DepthRepairs, ProtobufDecodesMixedNestingOnASmallStack) {
    const std::vector<byte> wire = pb_mix_wire(2000);
    on_stack([&] {
        protobuf::options o;
        o.max_depth = 1999;
        auto r = protobuf::decode<pb_mix>(wire, o);
        ASSERT_TRUE(r) << r.error().message();
        size_t n = 1;
        const pb_mix* p = &*r;
        for (;;) {
            EXPECT_EQ(p->v, 1);
            if (!p->kids.empty()) {
                EXPECT_EQ(p->kids.size(), 1u);
                EXPECT_EQ(p->w, 2);
                p = &*p->kids[0];
            } else if (!p->m.empty()) {
                EXPECT_EQ(p->m.size(), 1u);
                EXPECT_EQ(p->w, 2);
                p = &*p->m.begin()->second;
            } else {
                break;
            }
            ++n;
        }
        EXPECT_EQ(n, 2000u);
        o.max_depth = 1998;
        auto past = protobuf::decode<pb_mix>(wire, o);
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().code(), errc::depth_limit);
    }, 128 * 1024);
}

namespace {
    struct pb_snode;

    struct pb_by_v {
        bool operator()(const sgcl::tracked_ptr<pb_snode>& a, const sgcl::tracked_ptr<pb_snode>& b) const noexcept;
    };

    // a set of messages in every message: its new elements made apart, read
    // where they lie and moved in at once
    struct pb_snode {
        int32_t v = 0;
        sgcl::sorted_set<sgcl::tracked_ptr<pb_snode>, pb_by_v> kids;   // by pointer, as pb_mix's
        int32_t w = 0;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2);
            f.add("w", w).number(3);
        }
    };

    bool pb_by_v::operator()(const sgcl::tracked_ptr<pb_snode>& a, const sgcl::tracked_ptr<pb_snode>& b) const noexcept {
        return (b ? b->v : -1) > (a ? a->v : -1);
    }

    // n levels {v = 0; kids = {the next level, {v = 1}}; w = 2}, the
    // innermost {v = 0}; with bad, the innermost holds after v a field 4 of
    // wire type 6, refused (syntax)
    std::vector<byte> pb_set_wire(size_t n, bool bad) {
        std::string inner = bad ? std::string("\x08\x00\x26", 3) : std::string("\x08\x00", 2);
        for (size_t i = 1; i < n; ++i) {
            inner = std::string("\x08\x00", 2) + pb_field(2, inner) + pb_field(2, std::string("\x08\x01", 2)) + std::string("\x18\x02", 2);
        }
        std::vector<byte> out(inner.size());
        for (size_t i = 0; i < inner.size(); ++i) {
            out[i] = byte(uint8_t(inner[i]));
        }
        return out;
    }
}

// decode of 2 000 levels through a set of messages on 128 KB (DESIGN 1227,
// round 3): every level's deep element opens frames, so its block is held
// under them, after the frames of the levels inside it (with assertions, the
// holds are let go of in their order: _settle_acts asserts it); a level's
// second element is read by the frame. A failure deep inside leaves the set
// of a message merged into as it was: empty
TEST(DepthRepairs, ProtobufDecodesSetsOfMessagesOnASmallStack) {
    const std::vector<byte> wire = pb_set_wire(2000, false);
    const std::vector<byte> bad = pb_set_wire(2000, true);
    on_stack([&] {
        protobuf::options o;
        o.max_depth = 1999;
        auto r = protobuf::decode<pb_snode>(wire, o);
        ASSERT_TRUE(r) << r.error().message();
        size_t n = 1;
        const pb_snode* p = &*r;
        while (!p->kids.empty()) {
            ASSERT_EQ(p->kids.size(), 2u);
            EXPECT_EQ(p->v, 0);
            EXPECT_EQ(p->w, 2);
            const pb_snode& second = **std::next(p->kids.begin());
            EXPECT_EQ(second.v, 1);
            EXPECT_TRUE(second.kids.empty());
            p = &**p->kids.begin();
            ++n;
        }
        EXPECT_EQ(p->v, 0);
        EXPECT_EQ(n, 2000u);
        o.max_depth = 1998;
        auto past = protobuf::decode<pb_snode>(wire, o);
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().code(), errc::depth_limit);
        o.max_depth = 1999;
        pb_snode into;
        into.w = 5;
        auto failed = protobuf::merge(into, bad, o);
        ASSERT_FALSE(failed);
        EXPECT_EQ(failed.error().code(), errc::syntax);
        EXPECT_TRUE(into.kids.empty());
    }, 128 * 1024);
}

namespace {
    struct pb_item {
        int32_t a = 0;
        int32_t b = 0;
        string c;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
            f.add("c", c).number(3);
        }

        friend bool operator==(const pb_item& x, const pb_item& y) noexcept {
            return x.a == y.a && x.b == y.b;
        }

        friend bool operator<(const pb_item& x, const pb_item& y) noexcept {
            return x.a != y.a ? x.a < y.a : x.b < y.b;
        }
    };

    // a repeated field of messages in each kind of container
    struct pb_lists {
        vector<pb_item> v;
        sgcl::deque<pb_item> d;
        sgcl::list<pb_item> l;
        sgcl::sorted_set<pb_item> s;
        sgcl::immutable::vector<pb_item> i;
        sgcl::sorted_map<int64_t, pb_item> m;
        sgcl::sorted_set<int32_t> ns;   // flat elements, read by read_elements
        vector<string> vs;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("d", d).number(2);
            f.add("l", l).number(3);
            f.add("s", s).number(4);
            f.add("i", i).number(5);
            f.add("m", m).number(6);
            f.add("ns", ns).number(7);
            f.add("vs", vs).number(8);
        }
    };

    template<class C>
    std::vector<std::pair<int, int>> pb_items(const C& c) {
        std::vector<std::pair<int, int>> out;
        for (const pb_item& x : c) {
            out.emplace_back(x.a, x.b);
        }
        return out;
    }

    std::vector<std::pair<int64_t, std::pair<int, int>>> pb_entries(const sgcl::sorted_map<int64_t, pb_item>& m) {
        std::vector<std::pair<int64_t, std::pair<int, int>>> out;
        for (const auto& [k, x] : m) {
            out.emplace_back(k, std::pair<int, int>(x.a, x.b));
        }
        return out;
    }

    // Three elements of the field: {a: 1, b: 2}; {a: 5, c: the byte 0xff,
    // no UTF-8}: refused inside it, once a is set; {a: 7}
    std::vector<byte> pb_failing(uint32_t number, bool entries) {
        const std::string items[] = {std::string("\x08\x01\x10\x02", 4), std::string("\x08\x05\x1a\x01\xff", 5), std::string("\x08\x07", 2)};
        std::string out;
        for (int k = 0; k < 3; ++k) {
            if (entries) {
                std::string entry;
                entry += char(0x08);
                entry += char(2 + k);   // keys 2, 3, 4
                entry += pb_field(2, items[k]);
                out += pb_field(number, entry);
            } else {
                out += pb_field(number, items[k]);
            }
        }
        std::vector<byte> bytes(out.size());
        for (size_t i = 0; i < out.size(); ++i) {
            bytes[i] = byte(uint8_t(out[i]));
        }
        return bytes;
    }
}

// A merge into a vector, a deque and a list of messages by value that hold
// elements (DESIGN 1502, round 1): read_elements empties the container, so
// the old elements are read again from their bytes first, one at a time,
// then the new ones: {9, 9}, {8, 8} merged with {a: 1, b: 2} and {a: 7}
TEST(DepthRepairs, ProtobufAMergeReadsTheOldElementsAgain) {
    pb_lists x;
    for (const pb_item& e : {pb_item{9, 9}, pb_item{8, 8}}) {
        x.v.push_back(e);
        x.d.push_back(e);
        x.l.push_back(e);
    }
    std::string wire;
    for (uint32_t number = 1; number <= 3; ++number) {
        wire += pb_field(number, std::string("\x08\x01\x10\x02", 4));
        wire += pb_field(number, std::string("\x08\x07", 2));
    }
    std::vector<byte> bytes(wire.size());
    for (size_t i = 0; i < wire.size(); ++i) {
        bytes[i] = byte(uint8_t(wire[i]));
    }
    auto r = protobuf::merge(x, bytes);
    ASSERT_TRUE(r) << r.error().message();
    const std::vector<std::pair<int, int>> want = {{9, 9}, {8, 8}, {1, 2}, {7, 0}};
    EXPECT_EQ(pb_items(x.v), want);
    EXPECT_EQ(pb_items(x.d), want);
    EXPECT_EQ(pb_items(x.l), want);
}

// What a merge that fails inside the second of three new elements of a field
// leaves, per kind of container (DESIGN 1227): the messages by value of a
// vector, a deque and a list are read one at a time as read_elements adds
// them, the old ones read again from their bytes first (DESIGN 1502, round
// 1), so the field holds its old elements and the new ones before the
// failing one (before round 1 a vector and a deque held the failing one as
// far as it was read and the later ones default as well); a set and an
// immutable vector take their new elements at once at the field's end, so
// they stay as they were; a map holding entries keeps those before the
// failing one (merge_entries, as before), an empty map stays empty. Flat
// elements (numbers, strings) go through read_elements, which empties the
// container, adds the old ones again and the new ones one at a time: a set
// as much as a vector holds the old and the new before the failing one, no
// part of it, no default (the review's R2 table)
TEST(DepthRepairs, ProtobufAFailedMergeLeavesPerKindOfContainer) {
    const std::vector<std::pair<int, int>> old_two = {{9, 9}, {8, 8}};
    pb_lists x;
    x.v.push_back(pb_item{9, 9});
    x.v.push_back(pb_item{8, 8});
    x.d.push_back(pb_item{9, 9});
    x.d.push_back(pb_item{8, 8});
    x.l.push_back(pb_item{9, 9});
    x.l.push_back(pb_item{8, 8});
    x.s.insert(pb_item{9, 9});
    x.s.insert(pb_item{8, 8});
    x.i = x.i.push_back(pb_item{9, 9}).push_back(pb_item{8, 8});
    x.m[1] = pb_item{9, 9};
    for (uint32_t number = 1; number <= 6; ++number) {
        auto r = protobuf::merge(x, pb_failing(number, number == 6));
        ASSERT_FALSE(r) << number;
    }
    const std::vector<std::pair<int, int>> one_at_a_time = {{9, 9}, {8, 8}, {1, 2}};
    EXPECT_EQ(pb_items(x.v), one_at_a_time);
    EXPECT_EQ(pb_items(x.d), one_at_a_time);
    EXPECT_EQ(pb_items(x.l), one_at_a_time);
    const std::vector<std::pair<int, int>> sorted_two = {{8, 8}, {9, 9}};
    EXPECT_EQ(pb_items(x.s), sorted_two);
    EXPECT_EQ(pb_items(x.i), old_two);
    const std::vector<std::pair<int64_t, std::pair<int, int>>> kept = {{1, {9, 9}}, {2, {1, 2}}};
    EXPECT_EQ(pb_entries(x.m), kept);
    // flat elements: a sorted_set<int32_t> {1, 2} given a packed run 3, 4
    // and a varint cut short; a vector<string> ["a"] given "b", a string of
    // the byte 0xff (no UTF-8), "c"
    x.ns.insert(1);
    x.ns.insert(2);
    x.vs.push_back(string("a"));
    auto bytes_of = [](const std::string& w) {
        std::vector<byte> b(w.size());
        for (size_t k = 0; k < w.size(); ++k) {
            b[k] = byte(uint8_t(w[k]));
        }
        return b;
    };
    const std::string run = pb_field(7, std::string("\x03\x04\x80", 3));
    ASSERT_FALSE(protobuf::merge(x, bytes_of(run)));
    const std::string strs = pb_field(8, "b") + pb_field(8, "\xff") + pb_field(8, "c");
    ASSERT_FALSE(protobuf::merge(x, bytes_of(strs)));
    EXPECT_EQ(std::vector<int32_t>(x.ns.begin(), x.ns.end()), (std::vector<int32_t>{1, 2, 3, 4}));
    ASSERT_EQ(x.vs.size(), 2u);
    EXPECT_EQ(x.vs[0], "a");
    EXPECT_EQ(x.vs[1], "b");
    // an empty map, an empty set, an empty immutable vector: as they were
    // (round 3: elements that open no frame, as pb_item's, read as
    // read_elements adds them, none made apart, and the container emptied
    // again on the failure)
    pb_lists empty;
    ASSERT_FALSE(protobuf::merge(empty, pb_failing(6, true)));
    EXPECT_TRUE(empty.m.empty());
    ASSERT_FALSE(protobuf::merge(empty, pb_failing(4, false)));
    EXPECT_TRUE(empty.s.empty());
    ASSERT_FALSE(protobuf::merge(empty, pb_failing(5, false)));
    EXPECT_TRUE(empty.i.empty());
}

namespace {
    // A getter whose value cannot be copied, on the way to a message: the
    // writers walk it inside the getter's own call, under the net of the
    // stack left (DESIGN 1227)
    struct nc_node;

    struct nc_box {
        sgcl::tracked_ptr<nc_node> next;

        nc_box() = default;
        nc_box(const nc_box&) = delete;
        nc_box& operator=(const nc_box&) = delete;

        void describe(field_list& f) {
            f.add("next", next).number(1);
        }
    };

    struct nc_node {
        int32_t v = 0;
        nc_box box;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("box", box).number(2);
        }
    };

    // n nodes, 2n messages: a node and its box
    sgcl::tracked_ptr<nc_node> nc_chain(size_t n) {
        sgcl::tracked_ptr<nc_node> head;
        for (size_t i = n; i-- > 0;) {
            sgcl::tracked_ptr<nc_node> c = sgcl::make_tracked<nc_node>();
            c->v = int32_t(i + 1);
            c->box.next = head;
            head = c;
        }
        return head;
    }

    size_t nc_gets = 0;   // the getter's calls: one a node, the view applied at every level

    mapper_view<nc_node> nc_view() {
        return mapper_view<nc_node>({
            {"v", &nc_node::v, {.number = 1}},
            {"box", [](const nc_node& n) -> const nc_box& {
                 ++nc_gets;
                 return n.box;
             }, {.number = 2}},
        });
    }
}

// The writers' net: a chain through getters of values that cannot be copied
// (MapperAccessor::hold null) at the writers' limit, 128 messages, on 128
// KB: written, or refused by the net's invalid_argument, never a crash; the
// bytes and the JSON those of the members' walk
TEST(DepthRepairs, ProtobufWritersThroughGettersOfValuesThatCannotBeCopied) {
    const sgcl::tracked_ptr<nc_node> deep = nc_chain(64);   // 128 messages
    const sgcl::tracked_ptr<nc_node> past = nc_chain(65);
    const vector<byte> plain_bytes = protobuf::encode(*deep);
    const json plain_json = protobuf::to_json(*deep);
    const mapper_view<nc_node> view = nc_view();
    on_stack([&] {
        try {
            nc_gets = 0;
            EXPECT_EQ(protobuf::encode(*deep, view), plain_bytes);
            EXPECT_EQ(nc_gets, 64u);
        } catch (const std::invalid_argument& e) {
            EXPECT_NE(std::string(e.what()).find("too deep for the thread's stack"), std::string::npos) << e.what();
        }
        try {
            nc_gets = 0;
            EXPECT_EQ(protobuf::to_json(*deep, view), plain_json);
            EXPECT_EQ(nc_gets, 64u);
        } catch (const std::invalid_argument& e) {
            EXPECT_NE(std::string(e.what()).find("too deep for the thread's stack"), std::string::npos) << e.what();
        }
        EXPECT_THROW((void)protobuf::encode(*past, view), std::invalid_argument);
        EXPECT_THROW((void)protobuf::to_json(*past, view), std::invalid_argument);
    }, 128 * 1024);
    // on a stack of its own size, the same as the members' walk
    EXPECT_EQ(protobuf::encode(*deep, view), plain_bytes);
    EXPECT_EQ(protobuf::to_json(*deep, view), plain_json);
}

namespace {
    // a list of messages in every message
    struct pb_listed {
        int32_t v = 0;
        sgcl::list<sgcl::tracked_ptr<pb_listed>> kids;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2);
        }
    };

    // n messages inside one another through lists
    sgcl::tracked_ptr<pb_listed> pb_listed_chain(size_t n) {
        sgcl::tracked_ptr<pb_listed> head;
        for (size_t i = 0; i < n; ++i) {
            sgcl::tracked_ptr<pb_listed> c = sgcl::make_tracked<pb_listed>();
            c->v = 1;
            if (head) {
                c->kids.push_back(head);
            }
            head = c;
        }
        return head;
    }

    // n messages inside one another through sets
    sgcl::tracked_ptr<pb_snode> pb_set_chain(size_t n) {
        sgcl::tracked_ptr<pb_snode> head;
        for (size_t i = 0; i < n; ++i) {
            sgcl::tracked_ptr<pb_snode> c = sgcl::make_tracked<pb_snode>();
            c->v = 1;
            if (head) {
                c->kids.insert(head);
            }
            head = c;
        }
        return head;
    }

    // what writing on a small stack came to: the same bytes and JSON as on
    // the test's own stack, or the stack's refusal
    struct pb_small_written {
        size_t written = 0;
        size_t refused = 0;
        std::string other;   // a refusal of other words, or a mismatch
    };

    template<class T>
    void pb_write_small(const T& at, const T& past, const vector<byte>& bytes, const json& j, pb_small_written& out) {
        const auto refused = [&](const std::invalid_argument& e) {
            const std::string what = e.what();
            if (what.find("messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)") != std::string::npos) {
                ++out.refused;
            } else {
                out.other += what + "; ";
            }
        };
        try {
            if (protobuf::encode(at) == bytes) {
                ++out.written;
            } else {
                out.other += "encode wrote other bytes; ";
            }
        } catch (const std::invalid_argument& e) {
            refused(e);
        }
        try {
            if (protobuf::to_json(at) == j) {
                ++out.written;
            } else {
                out.other += "to_json wrote other JSON; ";
            }
        } catch (const std::invalid_argument& e) {
            refused(e);
        }
        // 129 messages: past the writers' limit, or the stack's refusal
        // before it, an invalid_argument either way
        for (int w = 0; w < 2; ++w) {
            try {
                if (w == 0) {
                    (void)protobuf::encode(past);
                } else {
                    (void)protobuf::to_json(past);
                }
                out.other += "129 messages written; ";
            } catch (const std::invalid_argument&) {
            }
        }
    }
}

// The writers through sets, maps and lists (DESIGN 1502): such a container's
// elements are written inside its own iteration, which alone keeps an element
// another actor may erase meanwhile, and what lies below them by calls as
// well, each such container asking for the stack left first. At the
// writers' limit, 128 messages, on 128 KB: written as on the test's own
// stack, or refused by invalid_argument, "messages nested too deep for the
// thread's stack (in a set, a map or a list, written by calls)", never a
// crash; on 48 KB refused so; 129 refused by invalid_argument
TEST(DepthRepairs, ProtobufWritersThroughSetsMapsAndListsOnASmallStack) {
    const pb_mapped m_at = pb_deep<pb_mapped>(128);
    const pb_mapped m_past = pb_deep<pb_mapped>(129);
    const sgcl::tracked_ptr<pb_listed> l_at = pb_listed_chain(128);
    const sgcl::tracked_ptr<pb_listed> l_past = pb_listed_chain(129);
    const sgcl::tracked_ptr<pb_snode> s_at = pb_set_chain(128);
    const sgcl::tracked_ptr<pb_snode> s_past = pb_set_chain(129);
    const vector<byte> m_bytes = protobuf::encode(m_at);
    const vector<byte> l_bytes = protobuf::encode(*l_at);
    const vector<byte> s_bytes = protobuf::encode(*s_at);
    const json m_json = protobuf::to_json(m_at);
    const json l_json = protobuf::to_json(*l_at);
    const json s_json = protobuf::to_json(*s_at);
    for (size_t stack : {size_t(128 * 1024), size_t(48 * 1024)}) {
        pb_small_written maps, lists, sets;
        on_stack([&] {
            pb_write_small(m_at, m_past, m_bytes, m_json, maps);
            pb_write_small(*l_at, *l_past, l_bytes, l_json, lists);
            pb_write_small(*s_at, *s_past, s_bytes, s_json, sets);
        }, stack);
        for (const pb_small_written* r : {&maps, &lists, &sets}) {
            EXPECT_EQ(r->written + r->refused, 2u) << stack << ": " << r->other;
            EXPECT_EQ(r->other, "") << stack;
            if (stack == 48 * 1024) {
                EXPECT_EQ(r->refused, 2u) << stack;
            }
        }
        std::printf("protobuf writers of 128 messages on %zu KB: through maps %zu of 2 written, lists %zu, sets %zu\n", stack / 1024, maps.written, lists.written, sets.written);
    }
}

namespace {
    // the messages one inside another through the first element of each list
    size_t pb_listed_depth(const pb_listed& p) {
        size_t n = 1;
        for (const pb_listed* q = &p; !q->kids.empty(); q = q->kids.begin()->get()) {
            ++n;
        }
        return n;
    }

    // messages by value one inside another, through a vector (a deque is read
    // by the same path; sgcl::deque takes no element type it is a member of)
    struct pb_by_vector {
        int32_t v = 0;
        sgcl::vector<pb_by_vector> kids;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2);
        }
    };

    // the same through a list of messages by value
    struct pb_by_list {
        int32_t v = 0;
        sgcl::list<pb_by_list> kids;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2);
        }
    };

    template<class T>
    T pb_valued_chain(size_t n) {
        T head;
        head.v = 1;
        for (size_t i = 1; i < n; ++i) {
            T c;
            c.v = 1;
            c.kids.push_back(std::move(head));
            head = std::move(c);
        }
        return head;
    }

    template<class T>
    size_t pb_valued_depth(const T& p) {
        size_t n = 1;
        for (const T* q = &p; !q->kids.empty(); q = &*q->kids.begin()) {
            ++n;
        }
        return n;
    }

    // 101 messages read on threads of 48 KB to 512 KB: read whole, or
    // refused by the net (depth_limit, "messages nested too deep for the
    // stack left"), never a crash; 48 KB refuses both readers, 512 KB reads
    // them (the print gives the sizes between)
    template<class T, class Depth>
    void pb_read_on_small_stacks(const char* through, const vector<byte>& wire, const json& doc, Depth depth) {
        {
            auto r = protobuf::decode<T>(wire.as_span());
            ASSERT_TRUE(r) << r.error().message();
            EXPECT_EQ(depth(*r), 101u) << through;
            auto j = protobuf::from_json<T>(doc);
            ASSERT_TRUE(j) << j.error().message();
            EXPECT_EQ(depth(*j), 101u) << through;
        }
        for (size_t stack : {size_t(48 * 1024), size_t(128 * 1024), size_t(192 * 1024), size_t(256 * 1024), size_t(512 * 1024)}) {
            size_t read = 0;
            size_t refused = 0;
            std::string other;
            std::string outcome;   // R read, - refused: decode, then from_json
            on_stack([&] {
                auto r = protobuf::decode<T>(wire.as_span());
                auto j = protobuf::from_json<T>(doc);
                for (const expected<T, protobuf::error>* e : {&r, &j}) {
                    outcome += *e ? "R" : "-";
                    if (*e) {
                        read += depth(**e) == 101 ? 1 : 0;
                        other += depth(**e) == 101 ? "" : "read short; ";
                    } else if ((*e).error().code() == errc::depth_limit && (*e).error().message().as_string_view().find("messages nested too deep for the stack left") != std::string_view::npos) {
                        ++refused;
                    } else {
                        other += std::string((*e).error().message().as_string_view()) + "; ";
                    }
                }
            }, stack);
            EXPECT_EQ(read + refused, 2u) << through << " " << stack << ": " << other;
            EXPECT_EQ(other, "") << through << " " << stack;
            if (stack == 48 * 1024) {
                EXPECT_EQ(refused, 2u) << through << " " << stack;
            }
            if (stack == 512 * 1024) {
                EXPECT_EQ(read, 2u) << through << " " << stack;
            }
            std::printf("protobuf readers of 101 messages through %s on %zu KB: %zu of 2 read (decode, from_json: %s)\n", through, stack / 1024, read, outcome.c_str());
        }
    }
}

// The readers through lists of pointers and of messages by value, and
// through vectors of messages by value (a deque's go by the same path;
// DESIGN 1502, round 1): their elements are read one at a time as
// read_elements adds them, each in read_elements' own element, the frames
// each opens run in its call, under the net of the stack left. 101 messages
// inside one another (decode's and from_json's limit, 100 inside the outer
// one) are read or refused by the net, never a crash. A vector's or a
// deque's pointers to messages are read by frames at any depth
// (ProtobufReadersThroughVectorsOfPointersOnASmallStack)
TEST(DepthRepairs, ProtobufReadersThroughListsOnASmallStack) {
    const sgcl::tracked_ptr<pb_listed> chain = pb_listed_chain(101);
    pb_read_on_small_stacks<pb_listed>("lists of pointers", protobuf::encode(*chain), protobuf::to_json(*chain), [](const pb_listed& p) { return pb_listed_depth(p); });
    const pb_by_list l = pb_valued_chain<pb_by_list>(101);
    pb_read_on_small_stacks<pb_by_list>("lists by value", protobuf::encode(l), protobuf::to_json(l), [](const pb_by_list& p) { return pb_valued_depth(p); });
    using by_vector = pb_by_vector;
    const by_vector v = pb_valued_chain<by_vector>(101);
    pb_read_on_small_stacks<by_vector>("vectors by value", protobuf::encode(v), protobuf::to_json(v), [](const by_vector& p) { return pb_valued_depth(p); });
}

namespace {
    // messages one inside another through a vector of pointers
    struct pb_by_pointers {
        int32_t v = 0;
        sgcl::vector<sgcl::tracked_ptr<pb_by_pointers>> kids;

        void describe(field_list& f) {
            f.add("v", v).number(1);
            f.add("kids", kids).number(2);
        }
    };

    size_t pb_pointers_depth(const pb_by_pointers& p) {
        size_t n = 1;
        for (const pb_by_pointers* q = &p; !q->kids.empty(); q = q->kids[0].get()) {
            ++n;
        }
        return n;
    }
}

// A vector's pointers to messages are read by frames (DESIGN 1502, round 1):
// each slot found by its index, its object made there, held and filled by
// frames, so 101 messages inside one another through vectors of pointers
// are read on a thread of 48 KB as on the test's own stack, by both readers
TEST(DepthRepairs, ProtobufReadersThroughVectorsOfPointersOnASmallStack) {
    sgcl::tracked_ptr<pb_by_pointers> head = sgcl::make_tracked<pb_by_pointers>();
    for (size_t i = 1; i < 101; ++i) {
        sgcl::tracked_ptr<pb_by_pointers> c = sgcl::make_tracked<pb_by_pointers>();
        c->v = 1;
        c->kids.push_back(head);
        head = c;
    }
    const vector<byte> wire = protobuf::encode(*head);
    const json doc = protobuf::to_json(*head);
    size_t read = 0;
    std::string other;
    on_stack([&] {
        auto r = protobuf::decode<pb_by_pointers>(wire.as_span());
        auto j = protobuf::from_json<pb_by_pointers>(doc);
        for (const expected<pb_by_pointers, protobuf::error>* e : {&r, &j}) {
            if (*e && pb_pointers_depth(**e) == 101) {
                ++read;
            } else {
                other += *e ? std::string("read short; ") : std::string((*e).error().message().as_string_view()) + "; ";
            }
        }
    }, 48 * 1024);
    EXPECT_EQ(read, 2u) << other;
}

// The readers' net: a merge into a map that holds entries reads the new
// values inside merge_entries' own call. Outside input reaches it: a decode
// fills the map, a merge of a second input goes into it. Only the values of
// that map are read there; a value's own maps are new and empty, read by
// frames, so the net is crossed once: at max_depth on 128 KB, and at 2 000
// with max_depth raised, the merge completes
TEST(DepthRepairs, ProtobufMergeIntoAMapThatHoldsEntries) {
    std::string first = std::string("\x08\x01", 2) + pb_field(2, std::string("\x08\x05", 2) + pb_field(2, std::string("\x08\x02", 2)));
    std::vector<byte> first_bytes(first.size());
    for (size_t i = 0; i < first.size(); ++i) {
        first_bytes[i] = byte(uint8_t(first[i]));
    }
    const std::vector<byte> at = pb_wire(101, true);
    const std::vector<byte> past = pb_wire(102, true);
    const std::vector<byte> far = pb_wire(2000, true);
    on_stack([&] {
        auto r = protobuf::decode<pb_mapped>(first_bytes);
        ASSERT_TRUE(r) << r.error().message();
        pb_mapped& x = *r;
        ASSERT_EQ(x.m.size(), 1u);
        auto merged = protobuf::merge(x, at);
        ASSERT_TRUE(merged) << merged.error().message();
        EXPECT_EQ(x.m.size(), 2u);   // 5 kept, 7 added
        size_t n = 1;
        for (const pb_mapped* p = &x; p->m.find(7) != p->m.end(); p = &*p->m.at(7)) {
            ++n;
        }
        EXPECT_EQ(n, 101u);
        auto r2 = protobuf::decode<pb_mapped>(first_bytes);
        ASSERT_TRUE(r2);
        pb_mapped& y = *r2;
        auto refused = protobuf::merge(y, past);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), errc::depth_limit);
        auto r3 = protobuf::decode<pb_mapped>(first_bytes);
        ASSERT_TRUE(r3);
        pb_mapped& z = *r3;
        protobuf::options o;
        o.max_depth = 1999;
        auto deep = protobuf::merge(z, far, o);
        ASSERT_TRUE(deep) << deep.error().message();
    }, 128 * 1024);
}

// What a level of nesting costs each of the four walks (DESIGN 1227): its
// frame on the explicit stack and its share of the walk's lists, beside the
// message read or the bytes and JSON written; linear in the depth, n against
// 4n (decode up to the max_depth asked, the others up to their limits). The
// bounds are the figures measured in Debug with about a tenth above them.
// decode: 3 129 B a level (3 153 allocated): the depth's lists of fields and
// places (a field_list and six vectors, made once a depth and kept for the
// call, as before the frames) and the node read; a chain's message, its last
// field a message, opens no frame (a frame is 168 B, in the stack's doubling
// blocks). Package 1242, round 1, added about 450 B a depth, inside the
// depth's lists: the room of 32 places and of 16 numbers of the message's
// type, so that a small message allocates neither list (8 to 10 blocks a
// call of a 2- or 15-byte message on the merge base, 4 now); before it,
// 2 681 B (2 721 allocated)
TEST(DepthRepairs, ProtobufDecodeMemoryPerLevel) {
    auto wire = [](size_t n) { return pb_wire(n, false); };
    auto decode = [](const std::vector<byte>& w) {
        protobuf::options o;
        o.max_depth = uint32_t(w.size());
        return protobuf::decode<pb_node>(w, o).has_value();
    };
    EXPECT_MEMORY_LINEAR(wire, decode, memory_linearity::Options{.n = 500, .peak_per_unit = 3450, .allocated_per_unit = 3500});
}

// from_json: 358 B a level (428 allocated): the node, its frame, its
// member's name on the error's path, its fields' marks, and the node held
// while it is read (DESIGN 1502: its tracked_ptr in the walk's vector, whose
// blocks double and are left to the sweep, and its act to let go of it;
// 208 B and 226 before), and where the frame's message and the act's object
// lie (DESIGN 1515: a 16 B anchored place in the frame and in the act, each
// in blocks that double, at most 64 B a level; 307 B and 366 before)
TEST(DepthRepairs, ProtobufFromJsonMemoryPerLevel) {
    auto text = [](size_t n) { return json::parse(pb_json_text(n, 0)).value(); };
    auto read = [](const json& j) { return protobuf::from_json<pb_node>(j).has_value(); };
    EXPECT_MEMORY_LINEAR(text, read, memory_linearity::Options{.n = 25, .peak_per_unit = 394, .allocated_per_unit = 471});
}

// encode: 57 B a level (60 allocated): the place of its length to write
// back, the bytes written and the message's object held while it is written
// (DESIGN 1502: its tracked_ptr in the walk's vector, whose blocks double and
// are left to the sweep; 26 B and 38 before); a chain's message, its last
// field a message, opens no frame (a frame is 120 B). From 24 levels: the
// vector's doubling blocks put 32 against 128 just past the meter's x6
TEST(DepthRepairs, ProtobufEncodeMemoryPerLevel) {
    auto chain = [](size_t n) { return pb_chain<pb_node>(n); };
    auto write = [](const sgcl::tracked_ptr<pb_node>& c) { return protobuf::encode(*c).size(); };
    EXPECT_MEMORY_LINEAR(chain, write, memory_linearity::Options{.n = 24, .peak_per_unit = 63, .allocated_per_unit = 66});
}

namespace {
    // a hashed map of n entries, text keys "k0" on: a map its writers stage
    // and put in the order of its keys (DESIGN 1502, round 1)
    struct pb_attrs {
        sgcl::map<string, int64_t> attrs;

        void describe(field_list& f) {
            f.add("attrs", attrs).number(1);
        }
    };

    // the same entries in a sorted map, which stages nothing: the control
    struct pb_sorted_attrs {
        sgcl::sorted_map<string, int64_t> attrs;

        void describe(field_list& f) {
            f.add("attrs", attrs).number(1);
        }
    };

    template<class T>
    sgcl::tracked_ptr<T> pb_attrs_of(size_t n) {
        sgcl::tracked_ptr<T> a = sgcl::make_tracked<T>();
        for (size_t i = 0; i < n; ++i) {
            a->attrs.insert_or_assign(string("k" + std::to_string(i)), int64_t(i) * 7);
        }
        return a;
    }

    // measured and printed, the figures the bounds' derivation reads
    template<class G, class F>
    memory_linearity::Result pb_linear_in(const char* what, G gen, F call, const memory_linearity::Options& o) {
        const memory_linearity::Result r = memory_linearity::measure(gen, call, o);
        if (!r.skipped) {
            std::printf("%s: %s", what, r.describe().c_str());
        }
        return r;
    }
}

// encode of a hashed map of n entries ("k0" on, values 7·i: about 13 bytes
// of output an entry), against the same entries in a sorted map, which
// stages nothing. Debug, request 90395: the control 42.8 B of peak an entry,
// 51.0 B allocated (the output block's doublings and the result); the
// hashed map 109.7 B and 168.4 B. The staging adds, an entry: its record,
// 32 B (sizeof(StagedEntry)), in a vector that doubles (about 33 B held at
// n = 4000, 64 B allocated over the doublings), its key's text, about 5 B
// (10 B over the doublings), and the room of the copy in key order, the
// map's bytes once more at the end of the output (13 B held, 26 B over a
// doubling): about 42.8 + 33 + 5 + 26 = 107 B of peak and
// 51 + 64 + 10 + 26 = 151 B allocated. Bounds: the measured figures with
// about a quarter of slack
TEST(DepthRepairs, ProtobufEncodeMemoryPerHashedMapEntry) {
    auto write = [](const auto& a) { return protobuf::encode(*a).size(); };
    const auto control = pb_linear_in("protobuf encode, sorted map (control)", pb_attrs_of<pb_sorted_attrs>, write,
                                      memory_linearity::Options{.n = 1000, .peak_per_unit = 55, .allocated_per_unit = 65});
    const auto r = pb_linear_in("protobuf encode, hashed map", pb_attrs_of<pb_attrs>, write,
                                memory_linearity::Options{.n = 1000, .peak_per_unit = 140, .allocated_per_unit = 210});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(control.ok) << control.describe();
    EXPECT_TRUE(r.ok) << r.describe();
}

// to_json of the same maps. Debug, request 90395: the control 156.7 B an
// entry, peak and allocated (the members' vector, their keys' texts, the
// object built and its index); the hashed map the same peak and 164.9 B
// allocated: the positions sorted, 8 B an entry (a std::vector<size_t> of
// exactly n), the members put in order where they lie (one object built,
// not two). Bounds: the measured figures with about a quarter of slack
TEST(DepthRepairs, ProtobufToJsonMemoryPerHashedMapEntry) {
    auto write = [](const auto& a) { return protobuf::to_json(*a).is_object(); };
    const auto control = pb_linear_in("protobuf to_json, sorted map (control)", pb_attrs_of<pb_sorted_attrs>, write,
                                      memory_linearity::Options{.n = 1000, .peak_per_unit = 200, .allocated_per_unit = 200});
    const auto r = pb_linear_in("protobuf to_json, hashed map", pb_attrs_of<pb_attrs>, write,
                                memory_linearity::Options{.n = 1000, .peak_per_unit = 200, .allocated_per_unit = 210});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(control.ok) << control.describe();
    EXPECT_TRUE(r.ok) << r.describe();
}

// to_json: 586 B a level (650 allocated, Debug, request 98994): the frame,
// its builder, the object built and its member's name. A frame is 160 B, in
// the stack's doubling blocks, about twice that a level; 32 B of it keep the
// anchor of its place, its anchors' mark and its elements' anchor (DESIGN
// 1502, round 2: 524 B and 588 B before)
TEST(DepthRepairs, ProtobufToJsonMemoryPerLevel) {
    auto chain = [](size_t n) { return pb_chain<pb_node>(n); };
    auto write = [](const sgcl::tracked_ptr<pb_node>& c) { return protobuf::to_json(*c).is_object(); };
    EXPECT_MEMORY_LINEAR(chain, write, memory_linearity::Options{.n = 32, .peak_per_unit = 645, .allocated_per_unit = 715});
}

// on_stack gives the stack it names (DESIGN 1227): asked for 131072 bytes,
// macOS made a thread of 143360 with pthread_attr_setstacksize, so a "128
// KB" depth test passed a walk that crashes a thread of exactly 128 KB
TEST(DepthRepairs, SmallStackGivesTheSizeItNames) {
    for (size_t size : {size_t(128 * 1024), size_t(512 * 1024)}) {
        size_t got = 0;
        on_stack([&] {
#if defined(__APPLE__)
            got = pthread_get_stacksize_np(pthread_self());
#elif !defined(_WIN32)
            pthread_attr_t attr;
            ASSERT_EQ(pthread_getattr_np(pthread_self(), &attr), 0);
            ASSERT_EQ(pthread_attr_getstacksize(&attr, &got), 0);
            pthread_attr_destroy(&attr);
#endif
        }, size);
#if defined(__APPLE__)
        EXPECT_EQ(got, size * small_stack::SanitizerFactor);
#elif !defined(_WIN32)
        EXPECT_LE(got, size * small_stack::SanitizerFactor);   // glibc takes its block and TLS from the region
#endif
    }
}

// ---------------------------------------------------------------- plist writers (enc-binary 15)

// A value a program built, nested deeper than a stack holds frames for:
// both writers recursed once a level
TEST(DepthRepairs, PlistWritersOfAVeryDeepValueOnASmallStack) {
    plist xml_deep = plist::array({});
    for (int i = 0; i < 5000; ++i) {
        xml_deep = plist::array({xml_deep});
    }
    plist binary_deep = plist::array({});
    for (int i = 0; i < 100000; ++i) {
        binary_deep = plist::array({binary_deep, plist::dictionary({plist::member{sgcl::string("k"), plist(int64_t(i % 3))}})});
    }
    size_t xml_size = 0, binary_size = 0;
    on_stack([&] {
        xml_size = xml_deep.to_xml().size();
        binary_size = binary_deep.to_binary().size();
    });
    EXPECT_GT(xml_size, 5000u * 5000u / 2);   // the tabs of each level
    EXPECT_GT(binary_size, 100000u);
    // the same texts as before for a small value: indentation, keys,
    // empty containers, the bytes of the binary form read back
    plist small = plist::dictionary({plist::member{sgcl::string("a"), plist::array({plist(int64_t(1)), plist::array({}), plist::dictionary({})})},
                                     plist::member{sgcl::string("b"), plist(sgcl::string("x<y"))}});
    EXPECT_EQ(std::string(small.to_xml().as_string_view()),
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
              "<plist version=\"1.0\">\n"
              "<dict>\n"
              "\t<key>a</key>\n"
              "\t<array>\n"
              "\t\t<integer>1</integer>\n"
              "\t\t<array/>\n"
              "\t\t<dict/>\n"
              "\t</array>\n"
              "\t<key>b</key>\n"
              "\t<string>x&lt;y</string>\n"
              "</dict>\n"
              "</plist>\n");
    auto back = plist::parse(small.to_binary());
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(*back, small);
}

// ---------------------------------------------------------------- JSONPath's bound of nodes (enc-text 15)

// The nodes a run may select, every segment's and its filters' queries'
// counted: at max_nodes exactly the answer, one past it limit_exceeded; the
// default bound, and the forms without options unbounded as before
namespace {
    // A run refused at its bound: a test of it fails, not aborts, when the
    // run answered (.error() of an answer is bad_variant_access, which
    // ended the whole program on the code before the bound held)
    template<class R>
    bool refused_at_bound(const R& r) {
        return !r && r.error().code() == errc::limit_exceeded;
    }
}

TEST(DepthRepairs, JsonPathMaxNodesBoundsARun) {
    auto doc = [](const char* text) { return json::parse(sgcl::string(text)).value(); };
    auto q = [](const char* text) { return json_path::parse(sgcl::string(text)).value(); };
    const json ten = doc("[0, 1, 2, 3, 4, 5, 6, 7, 8, 9]");
    // one segment: 10 nodes
    auto at = q("$[*]").select(ten, json_path::options{.max_nodes = 10});
    ASSERT_TRUE(at) << at.error().message();
    EXPECT_EQ(at->size(), 10u);
    auto past = q("$[*]").select(ten, json_path::options{.max_nodes = 9});
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), errc::limit_exceeded);
    auto paths = q("$[*]").nodes(ten, json_path::options{.max_nodes = 9});
    ASSERT_FALSE(paths);
    EXPECT_EQ(paths.error().code(), errc::limit_exceeded);
    auto with_paths = q("$[*]").nodes(ten, json_path::options{.max_nodes = 10});
    ASSERT_TRUE(with_paths);
    EXPECT_EQ((*with_paths)[9].path, sgcl::string("$[9]"));
    // the root alone selects nothing to count
    EXPECT_TRUE(q("$").select(ten, json_path::options{.max_nodes = 0}));
    // a descendant segment: {"a": [1, 2]} visits 4 nodes and selects 3
    const json small = doc("{\"a\": [1, 2]}");
    EXPECT_TRUE(q("$..*").select(small, json_path::options{.max_nodes = 7}));
    EXPECT_TRUE(refused_at_bound(q("$..*").select(small, json_path::options{.max_nodes = 6})));
    // a filter's tests and its query counted too: two elements tested (2),
    // @.x selects 1 node in the first (1), the element kept (1): 4
    const json two = doc("[{\"x\": 1}, {\"y\": 2}]");
    auto filtered = q("$[?@.x]").select(two, json_path::options{.max_nodes = 4});
    ASSERT_TRUE(filtered);
    EXPECT_EQ(filtered->size(), 1u);
    EXPECT_TRUE(refused_at_bound(q("$[?@.x]").select(two, json_path::options{.max_nodes = 3})));
    // the default: 2^20; $..*..*..* over a chain 200 deep selects about
    // 200^3 / 6 nodes, refused soon instead of growing without end
    // "Refused soon" is checked as growth, not against the clock (a bound of
    // 5 s read 6.6 s under TSan, cm-test 2026-10-13): past the bound a run
    // does the bound's work whatever the value, so a value 4 times larger
    // takes about as long (linearity.h's ratio, 6 at most), where a run that
    // went on would take 64 times as long (the chain, cubic) or 16 (the
    // filter, quadratic)
    EXPECT_EQ(json_path::options{}.max_nodes, size_t(1) << 20);
    auto chain_of = [](size_t depth) {
        return json::parse(sgcl::string(std::string(depth, '[') + std::string(depth, ']')), json::options{.max_depth = 1000}).value();
    };
    const json chain = chain_of(200);
    auto deep = q("$..*..*..*").select(chain, json_path::options{});
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().code(), errc::limit_exceeded);
    EXPECT_TRUE(q("$..*..*").select(chain, json_path::options{}));   // about 20 000: within it
    const auto cubic = q("$..*..*..*");
    // under a bound of 2^16: 100 levels (1.7·10^5 nodes) and 400 (1.1·10^7), both past it
    const json_path::options small_bound{.max_nodes = size_t(1) << 16};
    EXPECT_LINEAR(chain_of, [&](const json& c) { return cubic.select(c, small_bound).has_value(); },
                  linearity::Options{.n = 100, .max_n = 400, .repeats = 3});
    // a filter's query from the root visits the whole value for each node
    // tested and selects nothing: 10^4 elements, 10^8 visits, refused at the
    // bound (the visits counted, not only the selected nodes)
    auto flat_of = [](size_t n) {
        std::string many = "[0";
        for (size_t i = 1; i < n; ++i) {
            many += ",0";
        }
        return json::parse(sgcl::string(many + "]")).value();
    };
    const json flat = flat_of(10000);
    ASSERT_EQ(flat.size(), 10000u);
    const auto scan = q("$[?$..x]");
    auto all = scan.select(flat, json_path::options{.max_nodes = 1000000});
    ASSERT_FALSE(all);
    EXPECT_EQ(all.error().code(), errc::limit_exceeded);
    // under a bound of 10^5: 500 elements (2.5·10^5 visits) and 2 000 (4·10^6), both past it
    EXPECT_LINEAR(flat_of, [&](const json& f) { return scan.select(f, json_path::options{.max_nodes = 100000}).has_value(); },
                  linearity::Options{.n = 500, .max_n = 2000, .repeats = 3});
    // without options: no bound, the same answer
    EXPECT_EQ(q("$[*]").select(ten).size(), 10u);
    EXPECT_EQ(q("$..*").select(small).size(), 3u);
}

// A segment of several selectors counts each selector's nodes before it
// makes them (fix-fuzz-five B1): $[*,*,...,*] of W wildcards checked each
// against the count before the segment's, and made W times the bound's
// nodes before the run was refused (the review: 500 wildcards over 1 000
// zeros, 807 MB in the fuzzing's build for a bound of 1.46 MB). Exactly the
// bound still gives the answer; a run past it does the bound's work,
// whatever W
TEST(DepthRepairs, JsonPathUnionsCountEachSelector) {
    auto doc = [](const std::string& text) { return json::parse(sgcl::string(text)).value(); };
    auto q = [](const std::string& text) { return json_path::parse(sgcl::string(text)).value(); };
    const json ten = doc("[0, 1, 2, 3, 4, 5, 6, 7, 8, 9]");
    // four wildcards over ten elements: 40 nodes; the name, index, slice
    // and filter selectors count theirs too
    const auto four = q("$[*,*,*,*]");
    auto at = four.select(ten, json_path::options{.max_nodes = 40});
    ASSERT_TRUE(at) << at.error().message();
    EXPECT_EQ(at->size(), 40u);
    EXPECT_TRUE(four.nodes(ten, json_path::options{.max_nodes = 40}));
    EXPECT_TRUE(refused_at_bound(four.select(ten, json_path::options{.max_nodes = 39})));
    EXPECT_TRUE(refused_at_bound(four.nodes(ten, json_path::options{.max_nodes = 39})));
    // 1 + 2 nodes, the filter's 10 tests and the 1 it keeps (@ alone
    // selects nothing to count), 1: 15
    const auto mixed = q("$[0,1:3,?@>8,-1]");
    auto mixed_at = mixed.select(ten, json_path::options{.max_nodes = 15});
    ASSERT_TRUE(mixed_at);
    EXPECT_EQ(mixed_at->size(), 5u);
    EXPECT_TRUE(refused_at_bound(mixed.select(ten, json_path::options{.max_nodes = 14})));
    const auto under = q("$..[*,*]");   // the root visited (1), its ten twice (20), each of them visited (10)
    auto under_at = under.select(ten, json_path::options{.max_nodes = 31});
    ASSERT_TRUE(under_at);
    EXPECT_EQ(under_at->size(), 20u);
    EXPECT_TRUE(refused_at_bound(under.select(ten, json_path::options{.max_nodes = 30})));
    // the work past the bound is the bound's: W and 4W wildcards over
    // 1 000 zeros under a bound of 1 424 (the fuzzing's harness gives an
    // input of 6 404 bytes 1 024 + 6 404 / 16) do about the same, where
    // the run that made every selector's nodes did 4 times as much
    std::string zeros = "[0";
    for (int i = 1; i < 1000; ++i) {
        zeros += ",0";
    }
    const json many = doc(zeros + "]");
    auto wildcards = [](size_t w) {
        std::string t = "$[*";
        for (size_t i = 1; i < w; ++i) {
            t += ",*";
        }
        return json_path::parse(sgcl::string(t + "]")).value();
    };
    const json_path::options bound{.max_nodes = 1424};
    ASSERT_FALSE(wildcards(500).select(many, bound));
    EXPECT_LINEAR(wildcards, [&](const json_path& p) { return p.nodes(many, bound).has_value(); },
                  linearity::Options{.n = 100, .max_ratio = 2, .max_n = 400, .repeats = 3});
    // the memory the fuzzing's input held: 500 wildcards over 2 700 zeros, 6
    // 404 bytes, nothing made past the bound: under the harness's 64 a
    // byte. Its nodes are managed memory, counted in Debug only (Release
    // counts no managed memory, and the nodes' paths, short, none either)
    if (!memory_meter::managed_counted) {
        return;
    }
    std::string more = "[0";
    for (int i = 1; i < 2700; ++i) {
        more += ",0";
    }
    const json wide = doc(more + "]");
    const auto query = wildcards(500);
    ASSERT_EQ(query.to_string().size() + 1 + more.size() + 1, 6404u);
    memory_meter m;
    auto refused = query.nodes(wide, bound);
    m.stop();
    ASSERT_FALSE(refused);
    EXPECT_LT(m.managed().allocated_bytes + m.unmanaged().peak_bytes, 64u * 6404) << m.describe();
}

// Each element a filter tests counts 1 (fix-fuzz-five B5, as an XPath
// predicate's evaluation does): filters from the root one inside another
// test K^d elements of an array of K, and a test that keeps nothing counted
// nothing (the review: $[?$[?$[?$[?1==2]]]] over 100 zeros, 3.5 s with
// max_nodes 1 000 never met). Past the bound the run does the bound's work,
// whatever the array or the depth
TEST(DepthRepairs, JsonPathFilterTestsCount) {
    auto zeros = [](size_t k) {
        std::string t = "[0";
        for (size_t i = 1; i < k; ++i) {
            t += ",0";
        }
        return json::parse(sgcl::string(t + "]")).value();
    };
    auto nested = [](size_t d) {   // $[?$[?...$[?1==2]...]], d filters
        std::string t = "1==2";
        for (size_t i = 0; i < d; ++i) {
            t = "$[?" + t + "]";
        }
        return json_path::parse(sgcl::string(t)).value();
    };
    const json_path::options bound{.max_nodes = 1000};
    auto refused = [](const auto& r) { return !r && r.error().code() == errc::limit_exceeded; };
    // the exact count: $[?1==2] over ten tests ten and keeps none
    const json ten = zeros(10);
    EXPECT_TRUE(nested(1).select(ten, json_path::options{.max_nodes = 10}));
    EXPECT_TRUE(refused(nested(1).select(ten, json_path::options{.max_nodes = 9})));
    // two levels over ten: each of the outer ten tests runs the inner
    // query, ten tests: 10 + 100
    EXPECT_TRUE(nested(2).select(ten, json_path::options{.max_nodes = 110}));
    EXPECT_TRUE(refused(nested(2).select(ten, json_path::options{.max_nodes = 109})));
    // the review's: four levels over 100, refused at the bound
    EXPECT_TRUE(refused(nested(4).select(zeros(100), bound)));
    // over the array's width: 100 and 400 elements, three levels (the
    // run that counted no test did 64 times as much)
    const auto three = nested(3);
    EXPECT_LINEAR(zeros, [&](const json& a) { return three.select(a, bound).has_value(); },
                  linearity::Options{.n = 100, .max_ratio = 2, .max_n = 400, .repeats = 3});
    // over the depth: 2 and 8 levels over 100 (100^2 and 100^8 tests uncounted)
    const json hundred = zeros(100);
    EXPECT_LINEAR(nested, [&](const json_path& p) { return p.select(hundred, bound).has_value(); },
                  linearity::Options{.n = 2, .max_ratio = 2, .max_n = 8, .repeats = 3});
}

// The work inside one filter test counts too (fix-fuzz-five B6, as XPath
// charges a string-value it reads, DESIGN 560): a string a function reads
// (length, match, search, a pattern compiled for a test) or two strings
// compared cost 1 and a node for every 64 bytes (of the shorter, compared),
// a comparison of two arrays or objects each pair of values it walks; two
// numbers, booleans or nulls nothing. A test that read a string of the
// root's ($.s) read it again every time, unbounded by max_nodes (the review:
// $.a[?match($.s,"x*")] over a string of 400 000 bytes, 6.8 ms a test; a
// document of 1 MB, about 35 minutes under the default bound)
TEST(DepthRepairs, JsonPathFilterWorkCounts) {
    auto q = [](const char* text) { return json_path::parse(sgcl::string(text)).value(); };
    // {"s": n x's, "t": the same, "x": [n zeros], "y": the same, "a": [k zeros]}
    auto doc = [](size_t n, size_t k) {
        std::string zeros = "[0";
        for (size_t i = 1; i < n; ++i) {
            zeros += ",0";
        }
        std::string a = "[0";
        for (size_t i = 1; i < k; ++i) {
            a += ",0";
        }
        const std::string s = "\"" + std::string(n, 'x') + "\"";
        return json::parse(sgcl::string("{\"s\":" + s + ",\"t\":" + s + ",\"x\":" + zeros + "]" + ",\"y\":" + zeros + "]" +
                                        ",\"a\":" + a + "]}")).value();
    };
    // the exact counts over one element of a: .a's node (1), the test (1),
    // each query from the root ($.s, $.t, $.x, $.y: 1 each), the work, the
    // element kept (1). A string of 63 bytes is 1, of 64 bytes 2
    auto counts = [&](const char* query, size_t n, size_t count) {
        const json d = doc(n, 1);
        const auto p = q(query);
        auto at = p.select(d, json_path::options{.max_nodes = count});
        EXPECT_TRUE(at && at->size() == 1) << query << " " << n;
        EXPECT_TRUE(refused_at_bound(p.select(d, json_path::options{.max_nodes = count - 1}))) << query << " " << n;
    };
    // a regex run costs 1 + bytes x instructions / 64 (B7): "x*" is a
    // program of 6 instructions and "x" of 4 (the compiled sizes, asserted),
    // so 63 bytes of x* cost 1 + 378 / 64 = 6, 64 bytes 1 + 6 = 7, and 64
    // of x 1 + 4 = 5; the pattern compiled with the query, uncharged
    ASSERT_EQ(sgcl::encoding::detail::iregexp_compile("x*")->program_size(), 6u);
    ASSERT_EQ(sgcl::encoding::detail::iregexp_compile("x")->program_size(), 4u);
    counts("$.a[?match($.s, \"x*\")]", 63, 1 + 1 + 1 + 6 + 1);
    counts("$.a[?match($.s, \"x*\")]", 64, 1 + 1 + 1 + 7 + 1);
    counts("$.a[?search($.s, \"x\")]", 64, 1 + 1 + 1 + 5 + 1);
    counts("$.a[?length($.s) == 63]", 63, 1 + 1 + 1 + 1 + 1);       // the numbers compared: nothing
    counts("$.a[?length($.s) == 64]", 64, 1 + 1 + 1 + 2 + 1);
    counts("$.a[?$.s == $.t]", 63, 1 + 1 + 2 + 1 + 1);
    counts("$.a[?$.s == $.t]", 64, 1 + 1 + 2 + 2 + 1);
    counts("$.a[?$.s <= $.t]", 64, 1 + 1 + 2 + 2 + 2 + 1);           // < then ==: the strings compared twice
    counts("$.a[?$.x == $.y]", 3, 1 + 1 + 2 + (1 + 3) + 1);         // the two arrays and their 3 pairs
    // a pattern read from the document is compiled once a run, charged
    // then: its bytes and its program ("x*" from $.p: 1 + 2/64 + 6/4 = 2),
    // and its run over "xx" 1 + 2 x 6 / 64 = 1
    {
        const json d = json::parse(sgcl::string("{\"p\": \"x*\", \"s\": \"xx\", \"a\": [0]}")).value();
        const auto p = q("$.a[?match($.s, $.p)]");   // .a 1, test 1, $.s 1, $.p 1, compiled 2, run 1, kept 1
        EXPECT_TRUE(p.select(d, json_path::options{.max_nodes = 8}));
        EXPECT_TRUE(refused_at_bound(p.select(d, json_path::options{.max_nodes = 7})));
    }
    // past the bound the run does the bound's work whatever the value's
    // size: strings and arrays of 50 000 and 200 000, 1 000 elements of a
    // tested, a bound of 2 000 (the run that counted none did K·L)
    const json_path::options bound{.max_nodes = 2000};
    for (const char* query : {"$.a[?match($.s, \"x*\")]", "$.a[?$.x == $.y]", "$.a[?$.s == $.t]", "$.a[?length($.s) > 0]"}) {
        const auto p = q(query);
        EXPECT_TRUE(refused_at_bound(p.select(doc(50000, 1000), bound))) << query;
        EXPECT_LINEAR([&](size_t n) { return doc(n, 1000); }, [&](const json& d) { return p.select(d, bound).has_value(); },
                      linearity::Options{.n = 50000, .max_ratio = 2, .max_n = 200000, .repeats = 3});
    }
}

// The work of a regex and of a number kept as its text counts by what it
// does (fix-fuzz-five B7). txt::regex is Pike's machine, linear in the text
// times the program and never more (no backtracking), so a run costs 1 + bytes
// x instructions / 64 (search($.s, "(x{100}){150}"): 15 bytes of pattern, 15
// 003 instructions, over 40 KB took 0.72 s a test, charged 626); a pattern
// from the document is compiled once a run and charged its bytes and its
// program then (it was compiled for every test, charged by its 15 bytes);
// a number kept as its text (an integer past uint64) is read for each
// comparison, 1 + its digits / 64 (two literals of 400 000 digits: 2.1 ms a
// comparison, charged nothing)
TEST(DepthRepairs, JsonPathFilterProgramsCount) {
    auto q = [](const char* text) { return json_path::parse(sgcl::string(text)).value(); };
    auto zeros = [](size_t k) {
        std::string a = "[0";
        for (size_t i = 1; i < k; ++i) {
            a += ",0";
        }
        return a + "]";
    };
    auto parsed = [](const std::string& t) { return json::parse(sgcl::string(t)).value(); };
    // a pattern from the document, x{64}: 67 instructions (asserted). Over
    // one element of 64 x's: .a 1, test 1, $.s 1, $.p 1, compiled 1 + 5/64 +
    // 67/4 + 131/64 = 19 (its bytes, instructions and the compiler's 131
    // steps, asserted), run 1 + 64 x 67 / 64 = 68, kept 1: 92. Over two, the
    // second test finds it compiled (the same string): 1 + 2 x (1 + 1 + 1 +
    // 68 + 1) + 19 = 164
    ASSERT_EQ(sgcl::encoding::detail::iregexp_compile("x{64}")->program_size(), 67u);
    {
        sgcl::txt::detail::RegexCost cost;
        ASSERT_TRUE(sgcl::encoding::detail::iregexp_compile("x{64}", 20000, ~size_t(0), cost));
        ASSERT_EQ(cost.steps, 131u);
        ASSERT_TRUE(sgcl::encoding::detail::iregexp_compile("x*", 20000, ~size_t(0), cost));
        ASSERT_EQ(cost.steps, 3u);   // "x*" from $.p below: 3 / 64 = 0, its count unchanged
    }
    const auto from_value = q("$.a[?match($.s, $.p)]");
    for (auto [k, count] : {std::pair<size_t, size_t>{1, 92}, {2, 164}}) {
        const json d = parsed("{\"p\": \"x{64}\", \"s\": \"" + std::string(64, 'x') + "\", \"a\": " + zeros(k) + "}");
        auto at = from_value.select(d, json_path::options{.max_nodes = count});
        EXPECT_TRUE(at && at->size() == k) << k;
        EXPECT_TRUE(refused_at_bound(from_value.select(d, json_path::options{.max_nodes = count - 1}))) << k;
    }
    // numbers kept as their text: 30 digits each (past uint64), 60 / 64 =
    // 0: the comparison 1; 33 each, 66 / 64: 2; against a number held as
    // such only the text's digits: 64 of them, 1 + 1. $.n < $.m true, kept
    const std::string n30 = "1" + std::string(29, '0'), m30 = "2" + std::string(29, '0');
    const std::string n33 = "1" + std::string(32, '0'), m33 = "2" + std::string(32, '0');
    const std::string n64 = "1" + std::string(63, '0');
    for (auto [n, m, count] : {std::tuple<std::string, std::string, size_t>{n30, m30, 1 + 1 + 2 + 1 + 1}, {n33, m33, 1 + 1 + 2 + 2 + 1}}) {
        const json d = parsed("{\"n\": " + n + ", \"m\": " + m + ", \"a\": [0]}");
        ASSERT_TRUE(d["n"].number_text());
        const auto less = q("$.a[?$.n < $.m]");
        auto at = less.select(d, json_path::options{.max_nodes = count});
        EXPECT_TRUE(at && at->size() == 1) << n.size();
        EXPECT_TRUE(refused_at_bound(less.select(d, json_path::options{.max_nodes = count - 1}))) << n.size();
    }
    {
        const json d = parsed("{\"n\": " + n64 + ", \"a\": [0]}");
        const auto five = q("$.a[?$.n == 5]");   // .a 1, test 1, $.n 1, the comparison 1 + 64/64: 5, nothing kept
        auto at = five.select(d, json_path::options{.max_nodes = 5});
        EXPECT_TRUE(at && at->empty());
        EXPECT_TRUE(refused_at_bound(five.select(d, json_path::options{.max_nodes = 4})));
    }
    // the reviewer's: (x{100}){150} over 40 000 bytes, refused at once
    // under the default bound (40 000 x 15 003 / 64: 9.4 million)
    const auto heavy = q("$.a[?search($.s, \"(x{100}){150}\")]");
    auto text_doc = [&](size_t n, size_t k) { return parsed("{\"s\": \"" + std::string(n, 'x') + "\", \"a\": " + zeros(k) + "}"); };
    EXPECT_TRUE(refused_at_bound(heavy.select(text_doc(40000, 10), json_path::options{})));
    // past the bound the run does the bound's work (the old code: x 4):
    // over the text, 2 500 and 10 000 bytes, ten elements, the default
    // bound
    EXPECT_LINEAR([&](size_t n) { return text_doc(n, 10); }, [&](const json& d) { return heavy.select(d, json_path::options{}).has_value(); },
                  linearity::Options{.n = 2500, .max_ratio = 2, .max_n = 10000, .repeats = 3});
    // over the elements a pattern from the document is tested for, 1 000
    // and 4 000, a bound of 100 000 (compiled for each, the old code did
    // as many compiles as elements)
    const json_path::options bound{.max_nodes = 100000};
    EXPECT_LINEAR([&](size_t k) { return parsed("{\"p\": \"(x{100}){150}\", \"s\": \"x\", \"a\": " + zeros(k) + "}"); },
                  [&](const json& d) { return from_value.select(d, bound).has_value(); },
                  linearity::Options{.n = 1000, .max_ratio = 2, .max_n = 4000, .repeats = 3});
    // over the digits of two numbers kept as text, 25 000 and 100 000, 1
    // 000 elements, a bound of 100 000
    const auto less = q("$.a[?$.n < $.m]");
    EXPECT_LINEAR([&](size_t n) { return parsed("{\"n\": 1" + std::string(n - 1, '0') + ", \"m\": 2" + std::string(n - 1, '0') + ", \"a\": " + zeros(1000) + "}"); },
                  [&](const json& d) { return less.select(d, bound).has_value(); },
                  linearity::Options{.n = 25000, .max_ratio = 2, .max_n = 100000, .repeats = 3});
}

// A query's patterns compile once, with the query, and their programs are
// bounded in all (fix-fuzz-five B8): 20 000 instructions (txt::regex's own
// ceiling for one) and 2 for every byte of the query, past which the query
// is refused with limit_exceeded at the pattern; the same text is compiled
// once. A counted repetition spells 13 bytes out to 15 003 instructions,
// 240 KB ((x{100}){150}), and nothing bounded their sum: 50 such patterns in
// 1 456 bytes held 24 MB in the fuzzing's build (16 025 a byte)
TEST(DepthRepairs, JsonPathQueryPatternsBounded) {
    auto parse = [](const std::string& q) { return json_path::parse(sgcl::string(q)); };
    // the budget at its edge: a pattern is its literals and 3 more
    // instructions, a group nothing ((x{1000}){10}: 10 003, asserted); a
    // second pattern (y{1000}){q}y{r} of 1 000q + r + 3 makes the sum
    // 20 000 + 2 x the query's length exactly (q, r found for the length
    // they give), and one more y is refused at the second pattern
    auto program = [](const std::string& p) {
        auto re = sgcl::encoding::detail::iregexp_compile(p);
        return re ? re->program_size() : size_t(0);
    };
    ASSERT_EQ(program("(x{1000}){10}"), 10003u);
    auto second = [](size_t insts) {   // a pattern of `insts` instructions, insts - 3 = 1 000q + r
        const size_t y = insts - 3;
        return "(y{1000}){" + std::to_string(y / 1000) + "}y{" + std::to_string(y % 1000) + "}";
    };
    auto two = [&](size_t insts) { return "$[?match(@, \"(x{1000}){10}\") || match(@, \"" + second(insts) + "\")]"; };
    size_t edge = 0;
    for (size_t length = 40; length < 120 && !edge; ++length) {
        const size_t insts = 20000 + 2 * length - 10003;
        if (two(insts).size() == length && two(insts + 1).size() == length) {
            edge = insts;
        }
    }
    ASSERT_NE(edge, 0u);
    ASSERT_EQ(program(second(edge)), edge);
    EXPECT_TRUE(parse(two(edge))) << two(edge);
    auto past = parse(two(edge + 1));
    EXPECT_FALSE(past);
    if (!past) {   // the memory below is checked on code that does not refuse it too
        EXPECT_EQ(past.error().code(), errc::limit_exceeded);
        EXPECT_EQ(past.error().offset(), two(edge + 1).find("\"(y{")) << past.error().message();
    }
    // the reviewer's: 50 copies of one heavy pattern compile once
    std::string same = "$[?match(@,\"(x{100}){150}\")";
    for (int i = 1; i < 50; ++i) {
        same += " || match(@,\"(x{100}){150}\")";
    }
    same += "]";
    EXPECT_TRUE(parse(same));
    // memory a pattern: distinct heavy patterns, each 15 003 instructions
    // and a few more, in a query of k of them (30 bytes each past the
    // first): the budget lets 2 instructions a byte compile, 60 a pattern,
    // and a program past what is left of it is refused before any of it is
    // written (its length counted off its tree, fix-jsonpath-repeat), so the
    // query is refused after the first one or two. A program kept is its
    // exact room, 16 bytes an instruction: 2 x 16 = 32 bytes a query byte,
    // 960 a pattern, the first-bytes walk's marks (a byte an instruction)
    // only while the last one compiles: 1 000 held. Allocated the programs
    // and the walk's marks (60): 1 020, so 1 200. Measured 908.8 and 967.0;
    // before, the refused compile grew its room by doubling up to what was
    // left and a kept one was shrunk by a copy: 1 072.6 held and 2 877.4
    // allocated (1 293 and 3 097 when the bounds 2 400 and 3 840 were set,
    // fix-fuzz-five); before fix-fuzz-five every pattern was
    // compiled whole, 246 KB held a pattern
    auto distinct = [](size_t k) {
        std::string q = "$[?match(@,\"(x{100}){150}z0\")";
        for (size_t i = 1; i < k; ++i) {
            q += "||match(@,\"(x{100}){150}z" + std::to_string(i) + "\")";
        }
        return sgcl::string(q + "]");
    };
    if (memory_meter::unmanaged_counted()) {
        EXPECT_MEMORY_LINEAR(distinct, [](const sgcl::string& q) { return json_path::parse(q).has_value(); },
                             memory_linearity::Options{.n = 100, .peak_per_unit = 1000, .allocated_per_unit = 1200,
                                                       .which = memory_linearity::memory::unmanaged});
    }
}

// A pattern is charged what its program holds before the program is written
// (fix-jsonpath-repeat, the json_path fuzzing of fix-regex-class-memory: 7
// patterns (x{100}){150}zN and a run of '.'s in 6 438 bytes held 1 929 432
// bytes, past the harness's bound of 1 872 640). Its length is counted off
// its tree (txt::detail::program_length) and its classes' bytes beside it
// (RegexAccess's units): one past what is left of the query's budget is
// refused with nothing of it written, and one past txt::regex's own ceiling
// (20 000 instructions) is no program wherever it stands (a pattern that
// matches nothing, charged nothing); before, a compile was stopped where the
// budget was, so the same pattern was refused after another one (what was
// left under the ceiling) and no program alone.
//
// The memory of the refusal: the query's first pattern (15 005 instructions,
// 240 KB) kept and the second refused, never its room. Before, the second
// grew its room by doubling to what was left (5 135 instructions: 4 096 and
// 5 199 at once, 148 KB more). Measured 263 168 bytes at the peak
TEST(DepthRepairs, JsonPathPatternChargedBeforeItIsWritten) {
    using sgcl::encoding::detail::iregexp_compile;
    auto parse = [](const std::string& q) { return json_path::parse(sgcl::string(q)); };
    // the charge is what the program holds: 15 005 for (x{100}){150}z0
    // (I-Regexp's groups do not capture: 150 x 100 x's, z, 0 and 3)
    {
        sgcl::txt::detail::RegexCost cost;
        auto re = iregexp_compile("(x{100}){150}z0", 15005, ~size_t(0), cost);
        ASSERT_TRUE(re);
        EXPECT_EQ(cost.units, 15005u);
        EXPECT_EQ(re->program_size(), 15005u);
        EXPECT_FALSE(iregexp_compile("(x{100}){150}z0", 15004, ~size_t(0), cost));
        EXPECT_TRUE(cost.over);
        EXPECT_EQ(cost.units, 15005u);
    }
    // past the ceiling after another pattern: (x{1000}){21}, 21 003, is no
    // program, as it is alone; the query is read and its test is false
    const std::string ceiling = "$[?match(@, \"(x{1000}){10}\") || match(@, \"(x{1000}){21}\")]";
    auto past = parse(ceiling);
    ASSERT_TRUE(past) << past.error().message();
    auto alone = parse("$[?match(@, \"(x{1000}){21}\")]");
    ASSERT_TRUE(alone);
    const json doc = json::parse(sgcl::string("[\"" + std::string(21000, 'x') + "\", \"" + std::string(10000, 'x') + "\"]")).value();
    EXPECT_EQ(alone->select(doc).size(), 0u);
    EXPECT_EQ(past->select(doc).size(), 1u);   // the second element, by the first pattern
    // within the ceiling and past what is left: refused at that pattern
    const std::string two = "$[?match(@,\"(x{100}){150}z0\")||match(@,\"(x{100}){150}z1\")]";
    auto refused = parse(two);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), errc::limit_exceeded);
    EXPECT_EQ(refused.error().offset(), two.find("\"(x{100}){150}z1"));
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this build";
    }
    const sgcl::string q(two);
    size_t least = ~size_t(0);
    for (int i = 0; i < 3; ++i) {
        memory_meter m;
        const bool ok = json_path::parse(q).has_value();
        m.stop();
        EXPECT_FALSE(ok);
        least = std::min(least, m.unmanaged().peak_bytes);
    }
    EXPECT_LT(least, 15005u * 16 + 32768) << "the second pattern's room was taken";
}

// A pattern's compile work is bounded with its program (fix-fuzz-five B9): a
// body that writes nothing turns without an instruction, so (((){46}){46}){46}
// is 199 001 steps of the compiler (97 336 turns) for a program of 3, 0.3 ms.
// A query's patterns may take 1 100 000 steps (one pattern at txt::regex's
// own ceilings) and 64 for every byte of the query in all; a pattern from the
// value costs a node for every 64 steps of its compile. Before, 1 500
// distinct such patterns in a query of 53 KB took 35.6 s in the fuzzing's
// build, and 20 000 in a document of 440 KB 15.2 s under the default bound.
// The old code is linear too, with a huge constant: the parse is measured
// against a query of the same length and shape whose patterns turn little
TEST(DepthRepairs, JsonPathPatternCompileStepsBounded) {
    auto query = [](const char* pattern, size_t k) {
        std::string q = "$[?match(@,\"" + std::string(pattern) + "z0\")";
        for (size_t i = 1; i < k; ++i) {
            q += "||match(@,\"" + std::string(pattern) + "z" + std::to_string(i) + "\")";
        }
        return sgcl::string(q + "]");
    };
    // the same length: 18 bytes each, turning 97 336 times or 3
    const sgcl::string turning = query("(((){46}){46}){46}", 1000);
    const sgcl::string plain = query("(((ab){1}){1}){1}c", 1000);
    ASSERT_EQ(turning.size(), plain.size());
    auto refused = json_path::parse(turning);
    EXPECT_FALSE(refused);
    if (!refused) {   // the work below is checked on code that does not refuse it too
        EXPECT_EQ(refused.error().code(), errc::limit_exceeded);
        EXPECT_NE(std::string(refused.error().message().as_string_view()).find("steps"), std::string::npos) << refused.error().message().as_string_view();
    }
    ASSERT_TRUE(json_path::parse(plain));
    // the work, instructions counted in one run: about the plain query's
    // (the steps a byte, 64, cost about what a plain pattern's byte does);
    // the code that compiled every pattern did a thousand times its work
    EXPECT_TIME_RATIO([&] { return json_path::parse(plain).has_value(); }, [&] { return json_path::parse(turning).has_value(); }, 8.0,
                      linearity::Options{.repeats = 3});
    // a pattern at the step budget's edge compiles, alone in its query
    EXPECT_TRUE(json_path::parse(sgcl::string("$[?match(@,\"(((){46}){46}){46}\")]")));
    // patterns from the value: each compile charged 1 + 21/64 + 5/4 +
    // 199 007/64 (bytes, instructions, steps), so a bound of 100 000 refuses
    // a run over 20 000 distinct ones after about 32, whatever their number
    auto doc = [](size_t k) {
        std::string d = "{\"a\":[\"(((){46}){46}){46}z0\"";
        for (size_t i = 1; i < k; ++i) {
            d += ",\"(((){46}){46}){46}z" + std::to_string(i) + "\"";
        }
        return json::parse(sgcl::string(d + "]}")).value();
    };
    const auto tested = json_path::parse(sgcl::string("$.a[?match(\"\", @)]")).value();
    const json_path::options bound{.max_nodes = 100000};
    EXPECT_TRUE(refused_at_bound(tested.select(doc(20000), bound)));
    EXPECT_LINEAR(doc, [&](const json& d) { return tested.select(d, bound).has_value(); },
                  linearity::Options{.n = 2500, .max_ratio = 2, .max_n = 10000, .repeats = 3});
}

// A pattern's classes count by their bytes (fix-regex-class-memory, the
// review of fix-fuzz-five, B10). I-Regexp's '.' is [^\n\r] in txt::regex, a
// class, and every '.' was a class of its own: about 500 bytes and 750 ns of
// compiling each, where the budgets of B8 and B9 counted 16 bytes an
// instruction (a query of 19 000 '.'s held 9.8 MB, 459 bytes a byte past the
// harness's slack; 4 000 distinct patterns of 20 took 6.7 s to parse in the
// fuzzing's build). Classes are kept once for each text now, and a program
// counts in instructions' worth, 16 bytes each, its classes by their bytes
// (txt::detail::RegexAccess::units): in the query's budget, in the charge of
// a pattern from the value, and in the charge of a run
TEST(DepthRepairs, JsonPathClassesCountByTheirBytes) {
    using sgcl::encoding::detail::iregexp_compile;
    using sgcl::txt::detail::RegexAccess;
    auto parsed = [](const std::string& t) { return json::parse(sgcl::string(t)).value(); };
    auto q = [](const std::string& text) { return json_path::parse(sgcl::string(text)).value(); };
    // ".*" is [^\n\r]*: save, split, the class, jump, save, match (6
    // instructions), its class 48 bytes and no items (ASCII alone, the
    // bitmap answers above it): 3 more; "x*" has no class: its 6
    ASSERT_EQ(iregexp_compile(".*")->program_size(), 6u);
    ASSERT_EQ(RegexAccess::units(*iregexp_compile(".*")), 9u);
    ASSERT_EQ(RegexAccess::units(*iregexp_compile("x*")), 6u);
    {
        // its steps: the class sealed (1 and its 2 items) and the
        // compiler's own; under 64, so nothing in a charge below
        sgcl::txt::detail::RegexCost cost;
        ASSERT_TRUE(iregexp_compile(".*", 20000, ~size_t(0), cost));
        ASSERT_LT(cost.steps, 64u);
        ASSERT_EQ(cost.units, 9u);   // counted off the tree, as units() reads the program
    }
    // a run is charged the machine's work, not the memory
    // (fix-jsonpath-repeat, the review's R1: RegexAccess::work): ".*" is its
    // 6 instructions, its class holding no items (the bitmap answers, above
    // ASCII too, without asking any); a run over 64 bytes 1 + 64 x 6 / 64 =
    // 7 (charged by its 9 units it was 10); with .a 1, the test 1, $.s 1 and
    // the element kept 1: 11. [À-ÿ]* asks its one item of each code point
    // above ASCII: 7, a run 8, nothing kept (x is not in it): 11
    ASSERT_EQ(RegexAccess::work(*iregexp_compile(".*")), 6u);
    ASSERT_EQ(RegexAccess::work(*iregexp_compile("[\u00C0-\u00FF]*")), 7u);
    {
        const json d = parsed("{\"s\": \"" + std::string(64, 'x') + "\", \"a\": [0]}");
        const auto p = q("$.a[?match($.s, \".*\")]");
        auto at = p.select(d, json_path::options{.max_nodes = 11});
        EXPECT_TRUE(at && at->size() == 1);
        EXPECT_TRUE(refused_at_bound(p.select(d, json_path::options{.max_nodes = 10})));
        const auto items = q("$.a[?match($.s, \"[\u00C0-\u00FF]*\")]");
        auto none = items.select(d, json_path::options{.max_nodes = 11});
        EXPECT_TRUE(none && none->empty());
        EXPECT_TRUE(refused_at_bound(items.select(d, json_path::options{.max_nodes = 10})));
    }
    // from the value, compiled once a run: 1 + 2/64 + 9/4 + steps/64 = 3
    // (2 by its instructions), its run over "xx" 1 + 2 x 6 / 64 = 1; .a 1,
    // the test 1, $.s 1, $.p 1, kept 1: 9
    {
        const json d = parsed("{\"p\": \".*\", \"s\": \"xx\", \"a\": [0]}");
        const auto p = q("$.a[?match($.s, $.p)]");
        auto at = p.select(d, json_path::options{.max_nodes = 9});
        EXPECT_TRUE(at && at->size() == 1);
        EXPECT_TRUE(refused_at_bound(p.select(d, json_path::options{.max_nodes = 8})));
    }
    // the query's budget at its edge (as JsonPathQueryPatternsBounded's):
    // (x{1000}){10}, 10 003, and a second pattern of a '.' and
    // (y{1000}){q}y{r}: 1 + 1 000q + r + 3 instructions and the class's 3,
    // making the sum 20 000 + 2 x the query's length exactly; one more y is
    // refused at the second pattern (counted by instructions, 3 short)
    auto second = [](size_t units) {   // units - 7 = 1 000q + r
        const size_t y = units - 7;
        return ".(y{1000}){" + std::to_string(y / 1000) + "}y{" + std::to_string(y % 1000) + "}";
    };
    auto two = [&](size_t units) { return "$[?match(@, \"(x{1000}){10}\") || match(@, \"" + second(units) + "\")]"; };
    size_t edge = 0;
    for (size_t length = 40; length < 120 && !edge; ++length) {
        const size_t units = 20000 + 2 * length - 10003;
        if (two(units).size() == length && two(units + 1).size() == length) {
            edge = units;
        }
    }
    ASSERT_NE(edge, 0u);
    ASSERT_EQ(RegexAccess::units(*iregexp_compile(second(edge))), edge);
    EXPECT_TRUE(json_path::parse(sgcl::string(two(edge)))) << two(edge);
    auto past = json_path::parse(sgcl::string(two(edge + 1)));
    EXPECT_FALSE(past);
    if (!past) {
        EXPECT_EQ(past.error().code(), errc::limit_exceeded);
        EXPECT_EQ(past.error().offset(), two(edge + 1).find("\".(y{")) << past.error().message();
    }
}

// What a query of '.'s holds while it is parsed (fix-regex-class-memory): a
// '.' of the pattern is a byte of the query, seven of the translation
// ([^\n\r]) and one class occurrence of txt::regex — its node (32), its
// child index (4), its instruction (16; the room 48 at its last doubling, old
// and new at once, before fix-jsonpath-repeat) and a byte of the first-bytes
// walk — beside the
// translation (7, its own room by doubling up to 21 at a copy): 108 at
// most, so 128 a byte. The class once. Before: 500 to 550 a byte (seven
// nodes reserved for the seven bytes of the class, a class and its items'
// block for each '.', and their copies into the program). Measured
// unmanaged (the query's literals, its code and the regexes' state are
// managed). Measured 80.2 held and 115.0 allocated a '.' (90.5 and 139.6
// with the instructions' room by doubling, before fix-jsonpath-repeat; its
// exact room since); before fix-regex-class-memory, 475.9 and 606.2.
//
// And a query of the review's 4 000 distinct patterns of 20 '.'s (a 'z' and
// the pattern's number after them, about 37 bytes each), per pattern: each
// kept, 25 to 27 instructions (16 each, 432) and its class (48); its regex in
// the list of the query's (16, 48 at a doubling) and its text in the index
// of them (a node of 48 and a bucket's 16): 624, and the one compile under
// way: 768. Allocated, each compile's tree and program by doubling: the
// translation (about 150 bytes, 450 with its doublings), 26 nodes (832),
// their children and the concatenation's parts (350), the instructions'
// room (1 230 by doubling and the shrink's copy before fix-jsonpath-repeat,
// 430 its exact room since), the classes and their
// places (130), the first-bytes walk and the required run (300), and what
// is kept: about 3 900, so 4 800. Measured 686.0 held and 3 163.1 allocated
// (3 707.1 with the room's doublings and the shrink's copy, before
// fix-jsonpath-repeat: its exact room since); before fix-regex-class-memory,
// 2 622.0 and 14 427.1 (a class of 48 and a block of 48 for each '.')
TEST(DepthRepairs, JsonPathDotPatternsHoldTheirInstructions) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this build";
    }
    auto one = [](size_t n) { return sgcl::string("$[?match(@,\"" + std::string(n, '.') + "\")]"); };
    EXPECT_MEMORY_LINEAR(one, [](const sgcl::string& q) { return json_path::parse(q).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 128, .allocated_per_unit = 192,
                                                   .which = memory_linearity::memory::unmanaged});
    auto many = [](size_t k) {
        std::string q = "$[?match(@,\"" + std::string(20, '.') + "z0\")";
        for (size_t i = 1; i < k; ++i) {
            q += "||match(@,\"" + std::string(20, '.') + "z" + std::to_string(i) + "\")";
        }
        return sgcl::string(q + "]");
    };
    EXPECT_MEMORY_LINEAR(many, [](const sgcl::string& q) { return json_path::parse(q).has_value(); },
                         memory_linearity::Options{.n = 250, .peak_per_unit = 768, .allocated_per_unit = 4800,
                                                   .which = memory_linearity::memory::unmanaged});
}

// The time of a pattern of '.'s from the value (fix-regex-class-memory): a
// compile is charged by its program in instructions' worth and its steps,
// and a '.' compiled in about the time of 18 literals, so the default bound
// allowed about 30 times the work the charges assume (120 distinct
// patterns of 19 000 '.'s, 1.89 s). Now about a literal's: the run over
// distinct patterns of '.'s does about the work of the same run over
// patterns of x's (instructions counted, one run), both stopped at the
// bound: measured 1.87 (23.6 before); and it stays linear in the patterns,
// refused at the bound
TEST(DepthRepairs, JsonPathDotPatternsFromTheValueCostTheirCharge) {
    auto doc = [](char c, size_t k) {
        std::string d = "{\"a\":[\"" + std::string(2000, c) + "z0\"";
        for (size_t i = 1; i < k; ++i) {
            d += ",\"" + std::string(2000, c) + "z" + std::to_string(i) + "\"";
        }
        return json::parse(sgcl::string(d + "]}")).value();
    };
    const auto tested = json_path::parse(sgcl::string("$.a[?match(\"\", @)]")).value();
    const json_path::options bound{.max_nodes = 100000};
    const json dots = doc('.', 400), xs = doc('x', 400);
    EXPECT_TRUE(refused_at_bound(tested.select(dots, bound)));
    EXPECT_TRUE(refused_at_bound(tested.select(xs, bound)));
    EXPECT_TIME_RATIO([&] { return tested.select(xs, bound).has_value(); }, [&] { return tested.select(dots, bound).has_value(); }, 4.0,
                      linearity::Options{.repeats = 3});
    EXPECT_LINEAR([&](size_t k) { return doc('.', k); }, [&](const json& d) { return tested.select(d, bound).has_value(); },
                  linearity::Options{.n = 250, .max_ratio = 2, .max_n = 1000, .repeats = 3});
}

// A regex's run is charged the machine's work (fix-jsonpath-repeat, the
// review of fix-regex-class-memory R1): a class is kept once for its text,
// but each instruction that reads it asks its items of a code point, so
// [k items]{n} is n x k a code point, where its bytes counted n + k (a
// query of 57 KB, [<18 999 CJK characters>À-ÿ]{1000}[YZ], over 3.2 KB of
// text took 32 s within the default bound). The run charges each class
// instruction its class's items now (RegexAccess::work, five times under
// the fold), so both runs below stop at the default bound having done
// about the same work, counted in one run: a class of 2 001 items read by
// 200 instructions ([CJK x 2 000 À-ÿ]{200}[YZ], 400 403 a code point)
// against one of 1 item ([À-ÿ]{200}[YZ], 403), over strings of 16 é.
// Measured 0.22 (the wide run refused after a few strings); before, charged
// by the class's bytes, 35.6
TEST(DepthRepairs, JsonPathRunChargesAClassItemsPerInstruction) {
    std::string cjk;
    for (char32_t c = 0x4E00; c < 0x4E00 + 2000; ++c) {
        cjk += char(0xE0 | (c >> 12));
        cjk += char(0x80 | ((c >> 6) & 0x3F));
        cjk += char(0x80 | (c & 0x3F));
    }
    const auto wide = json_path::parse(sgcl::string("$.a[?search(@, \"[" + cjk + "\u00C0-\u00FF]{200}[YZ]\")]")).value();
    const auto narrow = json_path::parse(sgcl::string("$.a[?search(@, \"[\u00C0-\u00FF]{200}[YZ]\")]")).value();
    {
        auto re = sgcl::encoding::detail::iregexp_compile("[\u00C0-\u00FF]{2}");
        ASSERT_TRUE(re);
        // 2 class instructions, each its 1 item, and 3: 7
        EXPECT_EQ(sgcl::txt::detail::RegexAccess::work(*re), 7u);
        auto folded = sgcl::encoding::detail::iregexp_compile("x");
        ASSERT_TRUE(folded);
        EXPECT_EQ(sgcl::txt::detail::RegexAccess::work(*folded), 4u);   // no class: its instructions
    }
    std::string d = "{\"a\":[";
    for (int i = 0; i < 6000; ++i) {
        d += i ? ",\"" : "\"";
        for (int k = 0; k < 16; ++k) {
            d += "\u00E9";
        }
        d += "\"";
    }
    const json doc = json::parse(sgcl::string(d + "]}")).value();
    EXPECT_TRUE(refused_at_bound(wide.select(doc, json_path::options{})));
    EXPECT_TRUE(refused_at_bound(narrow.select(doc, json_path::options{})));
    EXPECT_TIME_RATIO([&] { return narrow.select(doc, json_path::options{}).has_value(); },
                      [&] { return wide.select(doc, json_path::options{}).has_value(); }, 4.0, linearity::Options{.repeats = 3});
}

// The path's charge at its step (DESIGN 408): {"<key>": 0} and $.*, one
// node selected, its path "$['<key>']" five bytes longer than the key. A
// path of 31 bytes costs nothing more, one of 32 and of 63 a node more, one
// of 64 two: nodes() holds at the count and is refused one below it, where
// select() holds at 1
TEST(DepthRepairs, JsonPathPathChargeAtItsStep) {
    const auto all = json_path::parse(sgcl::string("$.*")).value();
    for (auto [path, count] : {std::pair<size_t, size_t>{31, 1}, {32, 2}, {33, 2}, {63, 2}, {64, 3}}) {
        const std::string key(path - 5, 'k');
        const json one = json::parse(sgcl::string("{\"" + key + "\": 0}")).value();
        auto at = all.nodes(one, json_path::options{.max_nodes = count});
        ASSERT_TRUE(at) << path;
        ASSERT_EQ(at->size(), 1u);
        EXPECT_EQ((*at)[0].path.size(), path);
        auto below = all.nodes(one, json_path::options{.max_nodes = count - 1});
        ASSERT_FALSE(below) << path;
        EXPECT_EQ(below.error().code(), errc::limit_exceeded);
        EXPECT_TRUE(all.select(one, json_path::options{.max_nodes = 1})) << path;
    }
}

// nodes() under a bound counts a node's normalized path too, a node more
// for every whole 32 bytes of it (fix-fuzz-five 1): a path is as long as
// its node is deep, so the nodes alone let a bound of 2^20 nodes hold 2^20
// paths of 1.5 KB, $..*..* over 500 arrays one in another (4.5 GB from an
// input of 9 KB in the fuzzing)
TEST(DepthRepairs, JsonPathBoundCountsLongPaths) {
    auto chain_of = [](size_t depth) {
        return json::parse(sgcl::string(std::string(depth, '[') + std::string(depth, ']')), json::options{.max_depth = 1000}).value();
    };
    const auto pairs = json_path::parse(sgcl::string("$..*..*")).value();
    // 150 arrays: 149 · 148 / 2 = 11 026 nodes selected, and with the
    // nodes the descendant segments visit (150, then 150 - k from the array
    // at depth k) about 22 500 counted, within 2^15 for select(); their
    // paths ("$" and "[0]" a level, 3b + 1 bytes at depth b, made b - 1
    // times) add about 3/32 · 149^3 / 3 = 1.03·10^5 for nodes(): past it
    const json chain = chain_of(150);
    const json_path::options bound{.max_nodes = size_t(1) << 15};
    auto values = pairs.select(chain, bound);
    ASSERT_TRUE(values) << values.error().message();
    EXPECT_EQ(values->size(), 11026u);
    auto nodes = pairs.nodes(chain, bound);
    ASSERT_FALSE(nodes);
    EXPECT_EQ(nodes.error().code(), errc::limit_exceeded);
    // within a bound that holds them: the same nodes as without one
    auto all = pairs.nodes(chain, json_path::options{.max_nodes = size_t(1) << 18});
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(all->size(), 11026u);
    EXPECT_EQ(all->back().path.size(), 3u * 149 + 1);   // the deepest array, 149 levels below the root
    // the memory a run past its bound held, the fuzzing's shape (500
    // arrays): a path of L bytes is charged L / 32 rounded down and its
    // node 1, so (L / 32 - 1) + 1 <= its charge and the paths together
    // hold at most 32·max_nodes bytes, each with up to 22 bytes of room
    // reserved and its block's rounding on top: under 128·max_nodes, 8.4 MB
    // for 2^16 (3.2 MB measured; 40 MB before, the nodes' paths uncounted;
    // the nodes are managed memory, not counted here in Release)
    if (memory_meter::unmanaged_counted()) {
        const json deep = chain_of(500);
        const json_path::options small{.max_nodes = size_t(1) << 16};
        memory_meter m;
        auto past = pairs.nodes(deep, small);
        m.stop();
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().code(), errc::limit_exceeded);
        EXPECT_LT(m.unmanaged().peak_bytes, 128 * small.max_nodes) << m.describe();
    }
}

namespace {
    // A message whose last field is a message: read in its place, one after
    // another, with no frame of its own (DESIGN 1227); the path of an error
    // names the fields as when each opened a frame
    struct pb_chain_link {
        int32_t id = 0;
        string name;
        sgcl::tracked_ptr<pb_chain_link> next;
        vector<pb_chain_link> more;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("name", name).number(2);
            f.add("next", next).number(3);
            f.add("more", more).number(4);
        }
    };

    struct pb_chain_holder {
        vector<pb_chain_link> links;
        string after;

        void describe(field_list& f) {
            f.add("links", links).number(1);
            f.add("after", after).number(2);
        }
    };

    // levels links {id = 1, name = "n", next = ...}, the innermost {name = last; inner}
    std::string pb_chain_wire(int levels, const std::string& last, const std::string& inner) {
        std::string body = pb_field(2, last) + inner;
        for (int i = 0; i < levels; ++i) {
            body = std::string("\x08\x01", 2) + pb_field(2, "n") + pb_field(3, body);
        }
        return body;
    }

    sgcl::vector<byte> pb_bytes_of(const std::string& s) {
        sgcl::vector<byte> out;
        for (char c : s) {
            out.push_back(byte(uint8_t(c)));
        }
        return out;
    }
}

TEST(DepthRepairs, ProtobufAChainReadInPlaceNamesThePath) {
    // a failure at the chain's end names every link
    {
        const auto wire = pb_bytes_of(pb_chain_wire(3, "\xff", ""));
        auto m = protobuf::decode<pb_chain_link>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().code(), errc::invalid_utf8);
        EXPECT_EQ(m.error().path(), "/next/next/next/name");
    }
    // a chain read whole: its names off the path before the next field
    {
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", "")) + pb_field(2, "\xff"));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().path(), "/after");
    }
    // a chain whose last link opens a frame (a repeated field): its names
    // off the path at that frame's end
    {
        const std::string more = pb_field(4, pb_field(2, "m"));
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", more)) + pb_field(2, "\xff"));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().path(), "/after");
    }
    {
        const std::string more = pb_field(4, pb_field(2, "\xff"));
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", more)));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().path(), "/links/next/next/next/more/name");
    }
    // the last link's repeated field read in its place and nested past
    // InPlace (round 2): it opens frames, the chain's names owed under them
    {
        const std::string deep = pb_field(4, pb_field(4, pb_field(4, pb_field(2, "m"))));
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", deep)) + pb_field(2, "\xff"));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().path(), "/after");
    }
    {
        const std::string deep = pb_field(4, pb_field(4, pb_field(4, pb_field(2, "\xff"))));
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", deep)));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().path(), "/links/next/next/next/more/more/more/name");
    }
    // an element after the one that opened frames: the chain's names still
    // on the path when it fails
    {
        const std::string deep = pb_field(4, pb_field(4, pb_field(4, pb_field(2, "m")))) + pb_field(4, pb_field(2, "\xff"));
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", deep)));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().path(), "/links/next/next/next/more/name");
    }
    // read: every link and what follows the chain
    {
        const std::string more = pb_field(4, pb_field(2, "m"));
        const auto wire = pb_bytes_of(pb_field(1, pb_chain_wire(3, "x", more)) + pb_field(1, pb_chain_wire(1, "y", "")) + pb_field(2, "a"));
        auto m = protobuf::decode<pb_chain_holder>(wire);
        ASSERT_TRUE(m) << m.error().message();
        ASSERT_EQ(m->links.size(), 2u);
        const pb_chain_link& first = m->links[0];
        EXPECT_EQ(first.id, 1);
        ASSERT_TRUE(first.next && first.next->next && first.next->next->next);
        const pb_chain_link& last = *first.next->next->next;
        EXPECT_EQ(last.name, "x");
        EXPECT_EQ(last.id, 0);
        EXPECT_FALSE(last.next);
        ASSERT_EQ(last.more.size(), 1u);
        EXPECT_EQ(last.more[0].name, "m");
        ASSERT_TRUE(m->links[1].next);
        EXPECT_EQ(m->links[1].next->name, "y");
        EXPECT_EQ(m->after, "a");
        // and written back as read
        EXPECT_EQ(protobuf::encode(*m), wire);
    }
}
