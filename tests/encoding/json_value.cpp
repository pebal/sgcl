//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The value of JSON (E3): making one, reading it, new versions, JSON
// Pointer, the builder, equality and hash, the text, the collector.
#include <tests/encoding/json_common.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/encoding/document_values.h>
#include <sgcl/async.h>

#include <atomic>
#include <cmath>
#include <thread>

using namespace json_test;
using sgcl::encoding::errc;

namespace {
    json parsed(std::string_view s) {
        auto r = json::parse(text(s));
        EXPECT_TRUE(r) << s << (r ? "" : r.error().message().c_str());
        return r ? *r : json();
    }
}

TEST(JsonValue_Tests, Kinds) {
    EXPECT_EQ(sizeof(json), 24u);
    EXPECT_TRUE(json().is_null());
    EXPECT_TRUE(json(nullptr).is_null());
    EXPECT_EQ(exact_bool(json(true)), true);
    EXPECT_EQ(json(false).type(), json::kind::boolean);
    EXPECT_EQ(exact_int(json(int8_t(-5))), -5);
    EXPECT_EQ(exact_int(json(uint16_t(65535))), 65535);
    EXPECT_EQ(exact_uint(json(size_t(7))), 7u);
    EXPECT_EQ(exact_uint(json(UINT64_MAX)), UINT64_MAX);
    EXPECT_EQ(exact_int(json(UINT64_MAX)), std::nullopt);
    EXPECT_EQ(exact_int(json(INT64_MIN)), INT64_MIN);
    EXPECT_EQ(exact_uint(json(INT64_MIN)), std::nullopt);
    EXPECT_EQ(exact_double(json(2.5)), 2.5);
    EXPECT_EQ(exact_double(json(2.5f)), 2.5);
    EXPECT_EQ(exact_string(json("text")), sgcl::string("text"));
    EXPECT_EQ(exact_string(json(sgcl::string())), sgcl::string());
    EXPECT_TRUE(json(sgcl::string()).is_string());
    EXPECT_EQ(json::array({1, "a", nullptr}).type(), json::kind::array);
    EXPECT_EQ(json::object({{"a", 1}}).type(), json::kind::object);
    // one kind at a time
    json n(3);
    EXPECT_TRUE(n.is_number());
    EXPECT_TRUE(n.is_integer());
    EXPECT_FALSE(n.is_string());
    EXPECT_EQ(exact_bool(n), std::nullopt);   // a number is no boolean (DESIGN 857)
    EXPECT_EQ(n.as_bool(), true);              // but converts to one, not zero
    EXPECT_EQ(exact_string(n), std::nullopt);
    EXPECT_EQ(exact_int(json("3")), std::nullopt);   // a string is no integer (DESIGN 857)
    EXPECT_EQ(json("3").as_int(), 3);                // but converts to one
    EXPECT_EQ(exact_int(json(true)), std::nullopt);
    EXPECT_EQ(json(true).as_int(), 1);
}

// A number as any number type, exactly or not at all; as a double rounded
TEST(JsonValue_Tests, NumbersAsTypes) {
    EXPECT_EQ(exact_int(json(2.0)), 2);
    EXPECT_EQ(exact_int(json(2.5)), std::nullopt);
    EXPECT_EQ(exact_uint(json(-2.0)), std::nullopt);
    EXPECT_EQ(exact_int(json(-0.0)), 0);
    EXPECT_EQ(exact_int(json(9223372036854775808.0)), std::nullopt);
    EXPECT_EQ(exact_uint(json(9223372036854775808.0)), 9223372036854775808ull);
    EXPECT_EQ(exact_int(json(-9223372036854775808.0)), INT64_MIN);
    EXPECT_EQ(exact_uint(json(18446744073709551616.0)), std::nullopt);
    EXPECT_EQ(exact_int(json(1e300)), std::nullopt);
    EXPECT_EQ(exact_double(json(int64_t(9007199254740993))), 9007199254740992.0);
    EXPECT_FALSE(json(2.5).is_integer());
    EXPECT_TRUE(json(2.0).is_integer());
    EXPECT_TRUE(json(UINT64_MAX).is_integer());
    EXPECT_EQ(parsed("100000000000000000000000").number_text(), sgcl::string("100000000000000000000000"));
    EXPECT_FALSE(parsed("100000000000000000000000").is_integer());
    EXPECT_EQ(json(1).number_text(), std::nullopt);
}

// A key that is not there, an index past the end, a member asked of an
// array: null, so a chain never fails half-way
TEST(JsonValue_Tests, Lookups) {
    auto doc = parsed(R"({"user": {"name": "Ala", "tags": ["a", "b"]}, "count": 3, "": "empty key"})");
    EXPECT_EQ(exact_string(doc["user"]["name"]), sgcl::string("Ala"));
    EXPECT_EQ(exact_string(doc["user"]["tags"][1]), sgcl::string("b"));
    EXPECT_TRUE(doc["user"]["tags"][2].is_null());
    EXPECT_TRUE(doc["nobody"]["name"]["deeper"].is_null());
    EXPECT_TRUE(doc["count"]["x"].is_null());
    EXPECT_TRUE(doc[0].is_null());
    EXPECT_TRUE(doc["user"]["tags"]["0"].is_null());
    EXPECT_EQ(exact_string(doc[""]), sgcl::string("empty key"));
    EXPECT_EQ(exact_int(doc[sgcl::string("count")]), 3);
    EXPECT_TRUE(doc.contains("user"));
    EXPECT_TRUE(doc.contains(""));
    EXPECT_FALSE(doc.contains("tags"));
    EXPECT_EQ(doc.size(), 3u);
    EXPECT_EQ(doc["user"]["tags"].size(), 2u);
    EXPECT_EQ(doc["count"].size(), 0u);
    EXPECT_TRUE(json(1).empty());
    EXPECT_TRUE(json::array({}).empty());
    // the members in the order of the input, bound as [key, value]
    std::string keys;
    for (auto& [key, value] : doc.members()) {
        keys += std::string(key.as_string_view()) + ";";
    }
    EXPECT_EQ(keys, "user;count;;");
    std::string tags;
    for (auto& t : doc["user"]["tags"].elements()) {
        tags += exact_string(t)->as_string_view();
    }
    EXPECT_EQ(tags, "ab");
    EXPECT_TRUE(doc["count"].elements().empty());
    EXPECT_TRUE(doc["user"]["tags"].members().empty());
}

// Past 16 members an object is found by a keyed hash: the same answers,
// through set and erase too
TEST(JsonValue_Tests, LargeObjects) {
    for (int n : {15, 16, 17, 100, 5000}) {
        json::builder b;
        for (int i = 0; i < n; ++i) {
            b.set(sgcl::string("key" + std::to_string(i)), i);
        }
        json o = b.build();
        ASSERT_EQ(o.size(), size_t(n));
        for (int i = 0; i < n; ++i) {
            EXPECT_EQ(exact_int(o[sgcl::string("key" + std::to_string(i))]), i) << n;
        }
        EXPECT_FALSE(o.contains("key-1"));
        EXPECT_TRUE(o["missing"].is_null());
        EXPECT_EQ(o.members()[size_t(n - 1)].key, sgcl::string("key" + std::to_string(n - 1)));
        json changed = o.set("key0", "zero").set("new", true);
        EXPECT_EQ(exact_string(changed["key0"]), sgcl::string("zero"));
        EXPECT_EQ(exact_bool(changed["new"]), true);
        EXPECT_EQ(changed.size(), size_t(n + 1));
        EXPECT_EQ(exact_int(o["key0"]), 0);
        json fewer = changed.erase(sgcl::string("key" + std::to_string(n / 2)));
        EXPECT_EQ(fewer.size(), size_t(n));
        EXPECT_FALSE(fewer.contains(sgcl::string("key" + std::to_string(n / 2))));
        EXPECT_EQ(exact_bool(fewer["new"]), true);
        // parsed and written back, the order kept
        auto again = parsed(std::string(o.to_string().as_string_view()));
        EXPECT_EQ(again.to_string(), o.to_string());
        EXPECT_EQ(again, o);
    }
}

TEST(JsonValue_Tests, NewVersions) {
    auto doc = parsed(R"({"a": 1, "b": [1, 2]})");
    auto before = doc.to_string();
    auto set = doc.set("a", 2);
    auto added = doc.set("c", "x");
    auto erased = doc.erase("a");
    auto same = doc.erase("nothing");
    auto pushed = doc["b"].push_back(3);
    auto replaced = doc["b"].set(0, "first");
    auto past = doc["b"].set(5, "x");
    EXPECT_EQ(doc.to_string(), before);   // never changed
    EXPECT_EQ(set.to_string(), R"({"a":2,"b":[1,2]})");
    EXPECT_EQ(added.to_string(), R"({"a":1,"b":[1,2],"c":"x"})");
    EXPECT_EQ(erased.to_string(), R"({"b":[1,2]})");
    EXPECT_EQ(same, doc);
    EXPECT_EQ(pushed.to_string(), "[1,2,3]");
    EXPECT_EQ(replaced.to_string(), R"(["first",2])");
    EXPECT_EQ(past, doc["b"]);
    // on a value of another kind: an object of one member, an array of one element
    EXPECT_EQ(json(5).set("k", 1).to_string(), R"({"k":1})");
    EXPECT_EQ(json().push_back(1).to_string(), "[1]");
    EXPECT_EQ(json("s").set(0, 1), json("s"));
    EXPECT_EQ(json::array({}).push_back(json::object({})).to_string(), "[{}]");
}

// RFC 6901, section 5: the document and every pointer of the example
TEST(JsonValue_Tests, JsonPointerRfc6901) {
    auto doc = parsed(R"({"foo": ["bar", "baz"], "": 0, "a/b": 1, "c%d": 2, "e^f": 3, "g|h": 4, "i\\j": 5, "k\"l": 6, " ": 7, "m~n": 8})");
    EXPECT_EQ(doc.at_path(""), doc);
    EXPECT_EQ(doc.at_path("/foo")->to_string(), R"(["bar","baz"])");
    EXPECT_EQ(exact_string(*doc.at_path("/foo/0")), sgcl::string("bar"));
    EXPECT_EQ(exact_int(*doc.at_path("/")), 0);
    EXPECT_EQ(exact_int(*doc.at_path("/a~1b")), 1);
    EXPECT_EQ(exact_int(*doc.at_path("/c%d")), 2);
    EXPECT_EQ(exact_int(*doc.at_path("/e^f")), 3);
    EXPECT_EQ(exact_int(*doc.at_path("/g|h")), 4);
    EXPECT_EQ(exact_int(*doc.at_path("/i\\j")), 5);
    EXPECT_EQ(exact_int(*doc.at_path("/k\"l")), 6);
    EXPECT_EQ(exact_int(*doc.at_path("/ ")), 7);
    EXPECT_EQ(exact_int(*doc.at_path("/m~0n")), 8);
    // what is not there, and what is not a pointer
    EXPECT_EQ(doc.at_path("/foo/2"), std::nullopt);
    EXPECT_EQ(doc.at_path("/foo/01"), std::nullopt);
    EXPECT_EQ(doc.at_path("/foo/-"), std::nullopt);
    EXPECT_EQ(doc.at_path("/foo/0/x"), std::nullopt);
    EXPECT_EQ(doc.at_path("/nothing"), std::nullopt);
    EXPECT_EQ(doc.at_path("foo"), std::nullopt);
    EXPECT_EQ(doc.at_path("/m~2n"), std::nullopt);
    EXPECT_EQ(doc.at_path("/m~"), std::nullopt);
}

TEST(JsonValue_Tests, SetPath) {
    auto doc = parsed(R"({"user": {"name": "Ala", "tags": ["a"]}, "n": 1})");
    EXPECT_EQ(doc.set_path("/user/name", "Ola").to_string(), R"({"user":{"name":"Ola","tags":["a"]},"n":1})");
    EXPECT_EQ(doc.set_path("/user/age", 30).to_string(), R"({"user":{"name":"Ala","tags":["a"],"age":30},"n":1})");
    EXPECT_EQ(doc.set_path("/user/tags/-", "b").to_string(), R"({"user":{"name":"Ala","tags":["a","b"]},"n":1})");
    EXPECT_EQ(doc.set_path("/user/tags/1", "b").to_string(), R"({"user":{"name":"Ala","tags":["a","b"]},"n":1})");
    EXPECT_EQ(doc.set_path("/user/tags/0", "z").to_string(), R"({"user":{"name":"Ala","tags":["z"]},"n":1})");
    EXPECT_EQ(doc.set_path("/a/b/c", true).to_string(), R"({"user":{"name":"Ala","tags":["a"]},"n":1,"a":{"b":{"c":true}}})");
    EXPECT_EQ(json().set_path("/a", 1).to_string(), R"({"a":1})");
    EXPECT_EQ(doc.set_path("", 5), json(5));
    EXPECT_EQ(exact_int(doc.set_path("/a~1b", 1)["a/b"]), 1);
    // what cannot be done gives the value unchanged
    EXPECT_EQ(doc.set_path("/user/tags/5", "x"), doc);
    EXPECT_EQ(doc.set_path("/user/tags/01", "x"), doc);
    EXPECT_EQ(doc.set_path("/n/x", "x"), doc);
    EXPECT_EQ(doc.set_path("/user/name/x", "x"), doc);
    EXPECT_EQ(doc.set_path("user", "x"), doc);
    EXPECT_EQ(doc.to_string(), R"({"user":{"name":"Ala","tags":["a"]},"n":1})");
    // a thousand levels deep, without a stack of calls
    std::string pointer;
    for (int i = 0; i < 1000; ++i) {
        pointer += "/k";
    }
    auto deep = json().set_path(sgcl::string(pointer), 1);
    EXPECT_EQ(exact_int(*deep.at_path(sgcl::string(pointer))), 1);
}

// The levels of a pointer that are not there are made bottom up, one object
// of one member a token and nothing else kept a level (fix-fuzz-five 3: a
// pointer of 4 700 slashes, a level a byte, held each level on the chain of
// the containers as an empty object too, and its tokens' list grew by
// doubling, old and new at once). Null on the way is replaced by an object,
// as a member that is missing is (json.h)
TEST(JsonValue_Tests, SetPathMemoryALevel) {
    EXPECT_EQ(parsed(R"({"a": null})").set_path("/a/b/c", 1).to_string(), R"({"a":{"b":{"c":1}}})");
    EXPECT_EQ(parsed(R"({"a": {"x": 0}})").set_path("/a/b/c", 1).to_string(), R"({"a":{"x":0,"b":{"c":1}}})");
    EXPECT_EQ(parsed(R"({"a": {"b": null}})").set_path("/a/b/c", 1).to_string(), R"({"a":{"b":{"c":1}}})");
    EXPECT_EQ(json().set_path("///", 1).to_string(), R"({"":{"":{"":1}}})");
    // a level of "/" is a byte; from 2 500 levels to 10 000, a block past
    // 127 KB whole 16 KB pages (macOS), so 16 384 bytes of rounding over the
    // 7 500 levels between them
    constexpr double Rounding = 16384.0 / 7500;
    auto gen = [](size_t k) { return sgcl::string(std::string(k, '/')); };
    auto set = [](const sgcl::string& p) { return json().set_path(p, 1).is_object(); };
    // unmanaged (Release too): the tokens' list, a std::string a token (24
    // bytes, an empty one inline), asked once; by doubling it held its old
    // and its new block at once and allocated twice the last
    EXPECT_MEMORY_LINEAR(gen, set,
                         memory_linearity::Options{.n = 2500, .peak_per_unit = sizeof(std::string) + Rounding,
                                                   .allocated_per_unit = sizeof(std::string) + Rounding, .which = memory_linearity::memory::unmanaged});
    // managed (Debug): one allocation a level, its object's buffer of one
    // member (32 bytes) in a slot of 48 (measured: 2 501 and 10 001
    // allocations, 48.0 bytes a level); the chain of the containers on the
    // way holds only the levels that are there, none here (an empty object
    // a level before, and a list of members made for each)
    static_assert(sizeof(json::member) == 32);
    constexpr double LevelSlot = 48;
    if (memory_meter::managed_counted) {   // Debug: Release counts no managed memory
        EXPECT_MEMORY_LINEAR(gen, set,
                             memory_linearity::Options{.n = 2500, .peak_per_unit = LevelSlot, .allocated_per_unit = LevelSlot,
                                                       .which = memory_linearity::memory::managed});
    }
}

TEST(JsonValue_Tests, Builder) {
    json::builder squares;
    for (auto i : sgcl::range(5)) {
        squares.push_back(i * i);
    }
    EXPECT_EQ(squares.size(), 5u);
    EXPECT_EQ(squares.build().to_string(), "[0,1,4,9,16]");
    EXPECT_EQ(squares.size(), 0u);
    EXPECT_EQ(squares.build().to_string(), "[]");   // an empty builder builds []
    json::builder o;
    o.set("a", 1).set("b", 2).set("a", 3);
    EXPECT_EQ(o.build().to_string(), R"({"b":2,"a":3})");   // the last value wins
    // the builder is empty again and may build the other kind
    o.push_back(1);
    EXPECT_EQ(o.build().to_string(), "[1]");
    json::builder mixed;
    mixed.push_back(1);
    EXPECT_THROW(mixed.set("a", 1), std::logic_error);
    json::builder mixed2;
    mixed2.set("a", 1);
    EXPECT_THROW(mixed2.push_back(1), std::logic_error);
    // array from a range, object from a list with a key twice
    std::vector<int> v = {1, 2, 3};
    EXPECT_EQ(json::array(v).to_string(), "[1,2,3]");
    EXPECT_EQ(json::array(sgcl::vector<sgcl::string>{"x", "y"}).to_string(), R"(["x","y"])");
    EXPECT_EQ(json::object({{"k", 1}, {"k", 2}}).to_string(), R"({"k":2})");
    EXPECT_EQ(json::object({{"count", 10}, {"squares", json::array({1, 4})}}).to_string(), R"({"count":10,"squares":[1,4]})");
}

// Equal by value: numbers of every kind, objects in any order; equal
// values hash alike
TEST(JsonValue_Tests, EqualityAndHash) {
    auto eq = [](const json& a, const json& b) {
        EXPECT_EQ(a, b) << a.to_string().as_string_view() << " " << b.to_string().as_string_view();
        EXPECT_EQ(a.hash(), b.hash()) << a.to_string().as_string_view() << " " << b.to_string().as_string_view();
    };
    eq(json(1), json(1.0));
    eq(json(0), json(-0.0));
    eq(json(uint64_t(5)), json(5));
    eq(json(UINT64_MAX), json(18446744073709551615.0));   // as doubles
    eq(parsed("18446744073709551616"), json(18446744073709551616.0));
    eq(parsed("1e2"), json(100));
    eq(parsed("[1, {\"a\": [true, null], \"b\": \"x\"}]"), parsed("[1.0, {\"b\": \"x\", \"a\": [true, null]}]"));
    eq(parsed("{}"), json::object({}));
    eq(json("ż"), parsed("\"\\u017c\""));
    json::options keep;
    keep.keep_number_text = true;
    eq(json::parse(text("1.50"), keep).value(), json::parse(text("15e-1"), keep).value());
    eq(json::parse(text("2.0"), keep).value(), json(2));
    EXPECT_NE(json(1), json(2));
    EXPECT_NE(json(1), json("1"));
    EXPECT_NE(json(), json(false));
    EXPECT_NE(json(0), json(false));
    EXPECT_NE(parsed("[1, 2]"), parsed("[2, 1]"));
    EXPECT_NE(parsed("{\"a\": 1}"), parsed("{\"a\": 1, \"b\": 2}"));
    EXPECT_NE(parsed("{\"a\": 1}"), parsed("{\"b\": 1}"));
    EXPECT_NE(json(int64_t(9007199254740993)), json(int64_t(9007199254740992)));   // two integers: exactly
    EXPECT_NE(value_of(json::parse(text("1.0000000000000000000001"), keep)), value_of(json::parse(text("1"), keep)));
    // a hundred thousand arrays deep, built by hand: compared, hashed and
    // written without a stack of calls
    json a = json::array({});
    json b = json::array({});
    for (int i = 0; i < 100000; ++i) {
        a = json::array({a});
        b = json::array({b});
    }
    EXPECT_EQ(a, b);
    EXPECT_EQ(a.hash(), b.hash());
    EXPECT_EQ(a.to_string().size(), 200002u);
}

TEST(JsonValue_Tests, Text) {
    auto doc = parsed(R"({"a": [1, 2.5, -0.0, 1e21, 1e-7, 123456789012345678901234567890], "b": {"c": {}, "d": []}, "e": "<ż>\u0001", "f": null, "g": [true, false]})");
    EXPECT_EQ(doc.to_string(), R"({"a":[1,2.5,-0,1e+21,1e-7,123456789012345678901234567890],"b":{"c":{},"d":[]},"e":"<ż>\u0001","f":null,"g":[true,false]})");
    EXPECT_EQ(doc.to_string({0, true}), R"({"a":[1,2.5,-0,1e+21,1e-7,123456789012345678901234567890],"b":{"c":{},"d":[]},"e":"\u003cż\u003e\u0001","f":null,"g":[true,false]})");
    EXPECT_EQ(doc["b"].to_string(json::pretty), "{\n  \"c\": {},\n  \"d\": []\n}");
    EXPECT_EQ(parsed("[[1]]").to_string({4}), "[\n    [\n        1\n    ]\n]");
    EXPECT_EQ(json().to_string(), "null");
    EXPECT_EQ(json(0.1f).to_string(), "0.1");   // a float in a json is the number of its shortest digits
}

// The keys of one parse are made once: a thousand objects with the same
// fields share each key's string
TEST(JsonValue_Tests, KeysShared) {
    std::string t = "[";
    for (int i = 0; i < 1000; ++i) {
        t += (i ? "," : "") + std::string("{\"id\": ") + std::to_string(i) + ", \"name\": \"n\"}";
    }
    auto doc = parsed(t + "]");
    const void* id = doc[0].members()[0].key.object();
    for (size_t i = 1; i < 1000; ++i) {
        EXPECT_EQ(doc[i].members()[0].key.object(), id);
    }
}

// A large tree parsed while the collector runs, and read from threads
// while it runs again: immutable, shared with no lock
TEST(JsonValue_Tests, SurvivesTheCollector) {
    std::string t = "[";
    for (int i = 0; i < 20000; ++i) {
        t += (i ? "," : "") + std::string("{\"i\": ") + std::to_string(i) + ", \"s\": \"" + std::to_string(i * 7) + "\", \"a\": [" + std::to_string(i) + ", 1.5, {\"x\": null}]}";
    }
    t += "]";
    std::atomic<bool> stop = false;
    std::thread collector([&] {
        while (!stop) {
            sgcl::collector::force_collect(true);
        }
    });
    json doc;
    for (int round = 0; round < 3; ++round) {
        doc = parsed(t);
    }
    std::atomic<int> wrong = 0;
    std::vector<std::thread> readers;
    for (int k = 0; k < 4; ++k) {
        readers.emplace_back([&, k] {
            for (int i = k; i < 20000; i += 4) {
                auto& e = doc[size_t(i)];
                if (exact_int(e["i"]) != i || exact_string(e["s"]) != sgcl::string(std::to_string(i * 7)) || exact_int(e["a"][0]) != i || !e["a"][2]["x"].is_null()) {
                    ++wrong;
                }
            }
        });
    }
    for (auto& r : readers) {
        r.join();
    }
    stop = true;
    collector.join();
    EXPECT_EQ(wrong, 0);
    EXPECT_EQ(doc.to_string().as_string_view(), parsed(t).to_string().as_string_view());
}

// The accessors with a value for when there is none
TEST(JsonValue_Tests, AccessorsWithAFallback) {
    auto j = sgcl::encoding::json::parse(R"({"name":"Ala","age":7,"ok":true,"pi":2.5,"big":-1})");
    ASSERT_TRUE(j);
    EXPECT_EQ((*j)["name"].as_string(), "Ala");
    EXPECT_FALSE((*j)["missing"].is_string());
    EXPECT_EQ((*j)["age"].as_int(0), 7);
    EXPECT_EQ((*j)["name"].as_int(-1), -1);
    EXPECT_EQ((*j)["big"].as_uint(9), 9u);
    EXPECT_TRUE((*j)["ok"].as_bool(false));
    EXPECT_TRUE((*j)["age"].as_bool(false));   // 7: a number converts to a boolean, not zero (DESIGN 857)
    EXPECT_FALSE((*j)["name"].as_bool(false));   // "Ala": no boolean, the fallback
    EXPECT_EQ((*j)["pi"].as_double(0), 2.5);
    EXPECT_EQ((*j)["name"].as_double(1.5), 1.5);
}

// A number whose exponent has more digits than an int holds (what
// documents_fuzz found: 99e9999999991999 overflowed the exponent's int in
// the fast path): read as from_chars reads it, an infinity refused as a
// number past the range, a tiny one zero
TEST(JsonValue_Tests, AnExponentLongerThanAnInt) {
    EXPECT_FALSE(json::parse(sgcl::string("99e9999999991999")).has_value());
    auto tiny = json::parse(sgcl::string("99e-9999999991999"));
    ASSERT_TRUE(tiny.has_value());
    EXPECT_EQ(exact_double(*tiny).value_or(1.0), 0.0);
    auto fine = json::parse(sgcl::string("12e00000000000000000003"));
    ASSERT_TRUE(fine.has_value());
    EXPECT_EQ(exact_double(*fine).value_or(0.0), 12000.0);
}

// --- a program's coroutine resumed on another stack (DESIGN 823) -------------
namespace {
    using namespace sgcl::async;

    // The shape of NetIp_Tests.TextMadeInACoroutineResumedOnAnotherStack
    // (tests/net/ip.cpp): an object named at the top of a coroutine's loop,
    // the wait at its bottom
    struct NamedFloat {
        float f = 0;
        std::atomic<int> state = 0;   // 2: late, 3: taken

        SGCL_INLINE_HOT sgcl::string describe() const noexcept {
            return sgcl::encoding::json(f).to_string();
        }

        SGCL_INLINE_HOT optional<sgcl::string> check() const noexcept {
            if (state.load() == 2) {
                return sgcl::string("late ") + describe();
            }
            return nullopt;
        }

        SGCL_NOINLINE sgcl::string taken() const noexcept {
            return state.load() == 3 ? sgcl::string("taken") : sgcl::string();
        }
    };

    task<sgcl::string> name_float_after_wait(tracked_ptr<const NamedFloat> n, event ready) {
        for (;;) {
            if (auto e = n->check()) {
                co_return *e;
            }
            sgcl::string got = n->taken();
            if (!got.empty()) {
                co_return got;
            }
            co_await ready;
        }
    }

    // The coroutine's first run to its wait, by hand, in a deep frame below
    // the test's: whatever that run left in the frame about its stack is an
    // address there
    SGCL_NOINLINE void first_run_deep(task<sgcl::string>& t) {
        volatile char pad[32 * 1024];
        pad[0] = 0;
        t.resume();
        pad[sizeof(pad) - 1] = 0;
    }

    // That region of the stack written over with a byte no text holds
    SGCL_NOINLINE void scribble_stack() {
        volatile char pad[64 * 1024];
        for (size_t i = 0; i < sizeof(pad); ++i) {
            pad[i] = char(0xA5);
        }
    }
}

// A program's coroutine makes a json of a float after a wait it was resumed
// from on another stack. With detail::float_as_written inline (its buffer of
// the float's digits on the caller's stack, its view given to floating_of),
// clang (Homebrew 23.1.2, Apple 21; -O2 and -O3) kept the buffer's address of
// the first run in the frame and read the digits from there after the resume
// (LLVM issue 236815): no number, so the json held the double the
// float widens to, "0.10000000149011612". Out of line (DESIGN 823), the
// buffer is on the stack of each call. "0.1" is json(float)'s page
TEST(JsonValue_Tests, TextMadeInACoroutineResumedOnAnotherStack) {
    tracked_ptr<NamedFloat> n = make_tracked<NamedFloat>();
    n->f = 0.1f;
    sgcl::async::event ready;
    auto t = name_float_after_wait(n, ready);
    first_run_deep(t);
    ASSERT_FALSE(t.done());   // waiting: the event is not set
    scribble_stack();
    n->state = 2;
    ready.set();
    auto& got = t.wait();
    EXPECT_EQ(std::string(got.data(), got.size()), "late 0.1");
}

namespace {
    // An object of n members "k0000000": 0, ... (keys of one width, so that
    // every key's string is an object of one size)
    sgcl::string object_text(size_t n) {
        std::string t = "{";
        char key[16];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(key, sizeof key, "k%07zu", i);
            t += i ? ",\"" : "\"";
            t += key;
            t += "\":0";
        }
        t += "}";
        return sgcl::string(t);
    }
}

// A large object (past SmallObject members) keeps the index of its keys in
// managed memory, with its members (DESIGN 919): a document let go of keeps
// nothing the collector's trigger does not count. On 89c774d75 the index
// was plain, 8-16 B a member: 8 192 B an object of 1000 members (2048 slots).
// The measure is taken twice and the second kept: run after
// TextMadeInACoroutineResumedOnAnotherStack (the async runtime's threads
// started), the first measured round of the thread holds 65 536 B more of
// plain memory, once (1311 B an object of 50; 0 B in the round after it, and
// 0 B with the test alone; 2026-11-01, Release), no single allocation of 2
// KB or more among them; not the object's, its source not found yet
TEST(JsonValue_Tests, ALargeObjectKeepsItsIndexInManagedMemory) {
    const sgcl::string text = object_text(1000);
    (void)plain_bytes_per_object("json object of 1000 members, a round first", 50, [&](size_t) { return json::parse(text).value(); });
    EXPECT_LT(plain_bytes_per_object("json object of 1000 members", 50, [&](size_t) { return json::parse(text).value(); }), 256.0);
}

// The managed memory a parse of a large object takes a member (Debug, which
// counts managed memory, a block until its collection: the peak is what was
// allocated): the object's member (32 B), the parser's list of the members
// grown by doubling (blocks of 32 B a member, 64 B at most in all), the key's
// string and the parse's shared key, the index (2 slots of 4 B a member: n a
// power of two, past a page at n and at 4n, so that whole pages round alike).
// Measured (the final code) 190.7 B a member, peak and allocated; the bound
// about 20 % above
TEST(JsonValue_Tests, ALargeObjectsMemoryAMember) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto gen = [](size_t n) { return object_text(n); };
    auto parse = [](const sgcl::string& t) { return json::parse(t)->size(); };
    EXPECT_MEMORY_LINEAR(gen, parse,
                         memory_linearity::Options{.n = 4096, .peak_per_unit = 230, .allocated_per_unit = 230, .which = memory_linearity::memory::managed});
}
