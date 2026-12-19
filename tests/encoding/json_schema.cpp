//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json_schema: JSON Schema draft 2020-12. No validator is on the machine to
// hold it to, so json_schema/suite.json holds cases written from the two
// specifications keyword by keyword, in the JSON-Schema-Test-Suite's form
// (a schema, instances, valid or not); valid and validate must agree on
// each. Then the output's locations, what compile refuses, resources by $id,
// the formats as assertions, the depth, many threads on one schema, and the
// boundaries.
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    json j(const char* text) {
        auto v = json::parse(sgcl::string(text));
        if (!v) {
            throw std::runtime_error(std::string("bad test JSON: ") + text);
        }
        return *v;
    }

    json_schema compile(const char* text) {
        auto s = json_schema::compile(j(text));
        if (!s) {
            throw std::runtime_error(std::string("bad test schema: ") + text + ": " + std::string(s.error().message().as_string_view()));
        }
        return *s;
    }
}

TEST(JsonSchema_Tests, Suite) {
    std::ifstream f(source_root() / "tests/encoding/json_schema/suite.json", std::ios::binary);
    ASSERT_TRUE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    auto suite = json::parse(sgcl::string(ss.str()));
    ASSERT_TRUE(suite) << suite.error().message();
    size_t cases = 0;
    for (const auto& group : suite->elements()) {
        std::string name(group["description"].as_string().as_string_view());
        auto schema = json_schema::compile(group["schema"]);
        ASSERT_TRUE(schema) << name << ": " << schema.error().message();
        for (const auto& t : group["tests"].elements()) {
            bool want = t["valid"].as_bool(false);
            bool got = schema->valid(t["data"]);
            auto errors = schema->validate(t["data"]);
            EXPECT_EQ(got, want) << name << ": " << t["data"].to_string();
            EXPECT_EQ(errors.empty(), want) << name << ": " << t["data"].to_string() << (errors.empty() ? "" : ": " + std::string(errors[0].message.as_string_view()));
            ++cases;
        }
    }
    EXPECT_GT(cases, 250u);
}

TEST(JsonSchema_Tests, Output) {
    auto s = compile(R"({"$id": "https://example.com/order.json",
        "properties": {"items": {"type": "array", "items": {"$ref": "item.json"}}, "total": {"type": "number", "minimum": 0}},
        "required": ["items"],
        "$defs": {"item": {"$id": "item.json", "properties": {"name": {"type": "string"}, "qty": {"type": "integer", "minimum": 1}},
                           "required": ["name"]}}})");
    EXPECT_EQ(s.id(), "https://example.com/order.json");
    auto errors = s.validate(j(R"({"items": [{"name": "a", "qty": 1}, {"qty": 0}, {"name": 5}], "total": -1})"));
    ASSERT_EQ(errors.size(), 4u);
    EXPECT_EQ(errors[0].instance_location, "/items/1");
    EXPECT_EQ(errors[0].keyword_location, "/properties/items/items/$ref/required");
    EXPECT_EQ(errors[0].absolute_location, "https://example.com/item.json#/required");
    EXPECT_EQ(errors[0].message, "a required property is missing: name");
    EXPECT_EQ(errors[1].instance_location, "/items/1/qty");
    EXPECT_EQ(errors[1].keyword_location, "/properties/items/items/$ref/properties/qty/minimum");
    EXPECT_EQ(errors[2].instance_location, "/items/2/name");
    EXPECT_EQ(errors[2].keyword_location, "/properties/items/items/$ref/properties/name/type");
    EXPECT_EQ(errors[2].message, "an integer where the type is \"string\"");
    EXPECT_EQ(errors[3].instance_location, "/total");
    EXPECT_EQ(errors[3].absolute_location, "https://example.com/order.json#/properties/total/minimum");
    // keys escaped in the pointers
    auto esc = compile(R"({"properties": {"a/b~c": {"type": "string"}}})").validate(j(R"({"a/b~c": 1})"));
    ASSERT_EQ(esc.size(), 1u);
    EXPECT_EQ(esc[0].instance_location, "/a~1b~0c");
    EXPECT_EQ(esc[0].keyword_location, "/properties/a~1b~0c/type");
    EXPECT_EQ(esc[0].absolute_location, "https://schema.invalid/root.json#/properties/a~1b~0c/type");
    // anyOf: every branch's errors and its own; a match leaves none
    auto any = compile(R"({"anyOf": [{"type": "string"}, {"minimum": 5}]})");
    auto ae = any.validate(j("1"));
    ASSERT_EQ(ae.size(), 3u);
    EXPECT_EQ(ae[2].keyword_location, "/anyOf");
    EXPECT_TRUE(any.validate(j("6")).empty());
    auto one = compile(R"({"oneOf": [{"minimum": 1}, {"minimum": 2}]})").validate(j("3"));
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].message, "subschemas 0 and 1 of oneOf both match");
}

TEST(JsonSchema_Tests, CompileErrors) {
    for (const char* bad : {R"("string")", R"(1)", R"({"type": "text"})", R"({"type": []})", R"({"minLength": -1})", R"({"minLength": 1.5})",
                            R"({"required": [1]})", R"({"properties": []})", R"({"properties": {"a": 1}})", R"({"allOf": []})", R"({"items": 3})",
                            R"({"multipleOf": 0})", R"({"enum": 1})", R"({"$ref": "#/$defs/missing"})", R"({"$ref": "https://other.example/x.json"})",
                            R"({"$ref": "#nowhere"})", R"({"$schema": "http://json-schema.org/draft-07/schema#"})", R"({"$id": 1})",
                            R"({"$anchor": "1x"})", R"({"pattern": "(a)\\1"})", R"j({"pattern": "(?=a)"})j", R"({"patternProperties": {"(": {}}})",
                            R"({"dependentRequired": {"a": "b"}})", R"({"format": 1})", R"({"$id": "x.json#frag"})"}) {
        auto s = json_schema::compile(j(bad));
        EXPECT_FALSE(s) << bad;
        if (!s) {
            EXPECT_EQ(s.error().offset(), 0u) << bad;
        }
    }
    EXPECT_EQ(json_schema::compile(j(R"j({"pattern": "(?=a)"})j")).error().code(), errc::unsupported_value);
    EXPECT_EQ(json_schema::compile(j(R"({"$ref": "#/x"})")).error().code(), errc::missing_field);
    EXPECT_THROW(json_schema(j("1")), sgcl::bad_expected_access<error>);
    EXPECT_FALSE(json_schema::parse("{"));
    EXPECT_TRUE(json_schema::parse(R"({"type": "string"})")->valid(j("\"x\"")));
}

// The literal form (RULES 4 "Literals construct"): every text constructs the
// schema it spells, a json the schema it is, nothing converts into json on
// the way (a boolean schema is json_schema(json(true))). On 7348e34ea a
// literal reached json(const char*), a JSON string, and threw "a schema that
// is no object and no boolean" (the module review's D2, probe p8); a
// string, a slice or a char pointer did the same
namespace {
    template<class X>
    concept SchemaOf = requires(X x) { json_schema(x); };
    template<class X>
    concept ImplicitSchemaOf = std::is_convertible_v<X, json_schema>;
    template<class T>
    concept FromLiteralZero = requires { T(0); };
    template<class T>
    concept FromNullptr = requires { T(nullptr); };
    template<class T>
    concept FromTrue = requires { T(true); };
}

TEST(JsonSchema_Tests, ALiteralConstructsTheSchemaItSpells) {
    static_assert(SchemaOf<sgcl::string> && SchemaOf<const sgcl::string&> && SchemaOf<sgcl::string_slice> && SchemaOf<const char*> && SchemaOf<char*>
                  && SchemaOf<std::string> && SchemaOf<std::string_view> && SchemaOf<const char (&)[3]> && SchemaOf<char (&)[3]> && SchemaOf<json>
                  && SchemaOf<const json&>);
    static_assert(!SchemaOf<bool> && !SchemaOf<int> && !SchemaOf<double> && !SchemaOf<std::nullptr_t>);
    static_assert(!FromLiteralZero<json_schema> && !FromNullptr<json_schema> && !FromTrue<json_schema>);
    static_assert(!ImplicitSchemaOf<sgcl::string> && !ImplicitSchemaOf<const char*> && !ImplicitSchemaOf<std::string_view> && !ImplicitSchemaOf<json>);
    const char* text = R"({"type": "string", "minLength": 2})";
    auto check = [](const json_schema& s, const char* what) {
        EXPECT_TRUE(s.valid(j(R"("ab")"))) << what;
        EXPECT_FALSE(s.valid(j(R"("a")"))) << what;
        EXPECT_FALSE(s.valid(j("12"))) << what;
    };
    check(json_schema(R"({"type": "string", "minLength": 2})"), "a literal");
    check(json_schema(sgcl::string(text)), "a string");
    const sgcl::string whole(std::string("  ") + text);
    check(json_schema(whole.substr(2)), "a slice");
    check(json_schema(text), "a char pointer");
    check(json_schema(std::string(text)), "a std::string");
    check(json_schema(std::string_view(text)), "a view");
    check(json_schema(j(text)), "a json");
    // an array without a NUL is read to its end, never past
    struct {
        char text[17] = {'{', '"', 'm', 'i', 'n', 'L', 'e', 'n', 'g', 't', 'h', '"', ':', ' ', '2', ' ', '}'};
        char after[8] = "x";
    } unterminated;
    json_schema from_array(unterminated.text);
    EXPECT_FALSE(from_array.valid(j(R"("a")")));
    EXPECT_TRUE(from_array.valid(j(R"("ab")")));
    // a boolean schema is spelled through json
    EXPECT_FALSE(json_schema(json(false)).valid(j("1")));
    EXPECT_TRUE(json_schema(json(true)).valid(j("1")));
    // a text that is no schema: parse's error, thrown
    for (const char* bad : {"{", R"("string")", R"({"type": "text"})"}) {
        try {
            json_schema refused(bad);
            ADD_FAILURE() << bad;
        } catch (const sgcl::bad_expected_access<error>& e) {
            auto parsed = json_schema::parse(bad);
            ASSERT_FALSE(parsed) << bad;
            EXPECT_EQ(e.error().code(), parsed.error().code()) << bad;
            EXPECT_EQ(e.error().message(), parsed.error().message()) << bad;
        }
    }
}

TEST(JsonSchema_Tests, Resources) {
    sgcl::vector<json> resources;
    resources.push_back(j(R"({"$id": "https://example.com/address.json", "type": "object", "required": ["city"],
                              "properties": {"city": {"type": "string"}, "geo": {"$ref": "geo.json"}}})"));
    resources.push_back(j(R"({"$id": "https://example.com/geo.json", "type": "array", "prefixItems": [{"type": "number"}, {"type": "number"}], "items": false})"));
    auto s = json_schema::compile(j(R"({"$id": "https://example.com/person.json", "properties": {"home": {"$ref": "address.json"}}})"), resources);
    ASSERT_TRUE(s) << s.error().message();
    EXPECT_TRUE(s->valid(j(R"({"home": {"city": "Kraków", "geo": [50.06, 19.94]}})")));
    EXPECT_FALSE(s->valid(j(R"({"home": {"geo": [50.06, 19.94]}})")));
    EXPECT_FALSE(s->valid(j(R"({"home": {"city": "x", "geo": [1, 2, 3]}})")));
    auto e = s->validate(j(R"({"home": {"city": 1}})"));
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].absolute_location, "https://example.com/address.json#/properties/city/type");
    EXPECT_FALSE(json_schema::compile(j(R"({"$ref": "address.json"})"), resources));   // relative to the default base: no such resource
    sgcl::vector<json> no_id;
    no_id.push_back(j(R"({"type": "string"})"));
    EXPECT_FALSE(json_schema::compile(j("true"), no_id));
}

TEST(JsonSchema_Tests, Formats) {
    json_schema::options o;
    o.format_assertion = true;
    struct {
        const char* format;
        std::vector<const char*> good, bad;
    } cases[] = {
        {"date-time", {"2026-10-06T09:30:00Z", "2026-10-06t09:30:00.123+02:00", "1990-12-31T23:59:60Z", "1990-12-31T15:59:60-08:00"},
         {"2026-10-06 09:30:00Z", "2026-10-06T09:30:00", "2026-02-30T00:00:00Z", "2026-10-06T24:00:00Z", "1990-12-31T22:59:60Z"}},
        {"date", {"2024-02-29", "2026-12-31"}, {"2026-02-29", "2026-1-01", "20261006"}},
        {"time", {"09:30:00Z", "23:59:59.5+14:00"}, {"09:30:00", "9:30:00Z", "09:30:00+24:00"}},
        {"duration", {"P1D", "PT1H30M", "P1Y2M3DT4H5M6S", "P2W"}, {"P", "PT", "P1H", "P1W2D", "PT1S2M", "1D"}},
        {"email", {"jan@example.com", "a.b+c@sub.example.org", "x@[127.0.0.1]"}, {"jan", "@example.com", "a..b@example.com", "jan@-bad.com"}},
        {"hostname", {"example.com", "a-b.c", "localhost"}, {"-a.com", "a_b.com", "", "a..b"}},
        {"ipv4", {"192.168.0.1", "0.0.0.0"}, {"256.1.1.1", "01.1.1.1", "1.1.1", "1.1.1.1.1"}},
        {"ipv6", {"::1", "2001:db8::8a2e:370:7334", "::ffff:192.168.0.1", "1:2:3:4:5:6:7:8"}, {"1:2:3:4:5:6:7:8:9", "1::2::3", ":1", "12345::"}},
        {"uri", {"https://example.com/a?b#c", "urn:isbn:0451450523"}, {"/relative", "https://exa mple.com", "https://example.com/#a#b"}},
        {"uri-reference", {"/relative", "#frag", ""}, {"has space", "\\back"}},
        {"uuid", {"123e4567-e89b-12d3-a456-426614174000"}, {"123e4567e89b12d3a456426614174000", "123e4567-e89b-12d3-a456-42661417400g"}},
        {"json-pointer", {"", "/a/b~0~1"}, {"a", "/a~2"}},
        {"relative-json-pointer", {"0", "1/a", "2#"}, {"-1", "01", "/a"}},
        {"regex", {"^a+$", "[a-z]"}, {"(", "[a"}},
    };
    for (auto& c : cases) {
        auto s = json_schema::compile(j((std::string(R"({"format": ")") + c.format + "\"}").c_str()), o).value();
        auto lax = json_schema::compile(j((std::string(R"({"format": ")") + c.format + "\"}").c_str())).value();
        for (const char* g : c.good) {
            EXPECT_TRUE(s.valid(json(sgcl::string(g)))) << c.format << " " << g;
        }
        for (const char* b : c.bad) {
            EXPECT_FALSE(s.valid(json(sgcl::string(b)))) << c.format << " " << b;
            EXPECT_TRUE(lax.valid(json(sgcl::string(b)))) << c.format << " " << b;
        }
        EXPECT_TRUE(s.valid(json(1))) << c.format;   // only strings
    }
    EXPECT_TRUE(json_schema::compile(j(R"({"format": "x-unknown"})"), o)->valid(json(sgcl::string("anything"))));
}

TEST(JsonSchema_Tests, Depth) {
    json_schema::options o;
    o.max_depth = 3;
    auto s = json_schema::compile(j(R"({"items": {"items": {"items": {"type": "integer"}}}})"), o).value();
    EXPECT_TRUE(s.valid(j("[[[1]]]")));
    auto deep = json_schema::compile(j(R"({"items": {"items": {"items": {"items": {"type": "integer"}}}}})"), o).value();
    EXPECT_FALSE(deep.valid(j("[[[[1]]]]")));
    auto e = deep.validate(j("[[[[1]]]]"));
    ASSERT_FALSE(e.empty());
    // a recursive schema walks as deep as the instance, within max_depth
    auto tree = compile(R"({"type": "object", "properties": {"child": {"$ref": "#"}}})");
    std::string text = "{}";
    for (int i = 0; i < 200; ++i) {
        text = "{\"child\": " + text + "}";
    }
    EXPECT_TRUE(tree.valid(j(text.c_str())));
}

TEST(JsonSchema_Tests, ManyThreads) {
    auto s = compile(R"({"type": "array", "items": {"type": "object", "properties": {"n": {"type": "integer", "multipleOf": 3}}, "required": ["n"]}, "uniqueItems": true})");
    std::string good = "[", bad = "[";
    for (int i = 0; i < 300; ++i) {
        good += (i ? "," : "") + std::string("{\"n\": ") + std::to_string(i * 3) + "}";
        bad += (i ? "," : "") + std::string("{\"n\": ") + std::to_string(i * 3 + (i == 150)) + "}";
    }
    good += "]";
    bad += "]";
    sgcl::vector<sgcl::async::task<int>> tasks;
    for (int t = 0; t < 8; ++t) {
        tasks.push_back(sgcl::async::spawn([](json_schema s, std::string g, std::string b) -> sgcl::async::task<int> {
            int ok = 0;
            auto gj = json::parse(sgcl::string(g)).value();
            auto bj = json::parse(sgcl::string(b)).value();
            for (int k = 0; k < 20; ++k) {
                ok += s.valid(gj) && !s.valid(bj) && s.validate(bj).size() == 1;
                co_await sgcl::async::yield();
            }
            co_return ok;
        }(s, good, bad)));
    }
    for (auto& t : tasks) {
        EXPECT_EQ(t.wait(), 20);
    }
    sgcl::async::scheduler::stop();
}

TEST(JsonSchema_Tests, Boundaries) {
    json_schema any;
    EXPECT_TRUE(any.valid(j("null")));
    EXPECT_TRUE(any.validate(j(R"({"a": [1]})")).empty());
    EXPECT_EQ(any.id(), "https://schema.invalid/root.json");
    json_schema copy = any;
    json_schema moved = std::move(copy);
    EXPECT_TRUE(moved.valid(j("1")));
    auto none = compile("false");
    EXPECT_FALSE(none.valid(j("1")));
    ASSERT_EQ(none.validate(j("1")).size(), 1u);
    EXPECT_EQ(none.validate(j("1"))[0].keyword_location, "");
    EXPECT_TRUE(compile("{}").valid(j("[]")));
    // load
    std::string path = (sgcl_test::temp_root() / ("sgcl_json_schema_" + std::to_string(::getpid()) + ".json")).string();
    {
        std::ofstream out(path);
        out << R"({"type": "integer"})";
    }
    auto loaded = json_schema::load(sgcl::string(path));
    ASSERT_TRUE(loaded);
    EXPECT_TRUE(loaded->valid(j("3")));
    // the path only read: a view, a std::string and a char pointer as they
    // are (on 7348e34ea a const string&, a std::string_view refused; the
    // module review's D6)
    static_assert(requires(std::string_view v) { json_schema::load(v); });
    EXPECT_TRUE(json_schema::load(std::string_view(path))->valid(j("3")));
    EXPECT_TRUE(json_schema::load(path)->valid(j("3")));
    EXPECT_TRUE(json_schema::load(path.c_str())->valid(j("3")));
    std::filesystem::remove(path);
    EXPECT_EQ(json_schema::load(sgcl::string(path)).error().code(), errc::io);
}

// DESIGN 560: the violations' paths are kept as places of the levels and
// made into strings at the end; an applicator that drops its violations
// (anyOf here, its first branch failing, its second matching) drops their
// places but its own level's and its ancestors', which the violations
// after it share. Expected from the basic output's form (the Output test):
// the instance's pointer, the keywords' path, the base and the pointer
TEST(JsonSchema_Tests, PathsAfterDroppedViolations) {
    auto s = json_schema::compile(json::parse(string(R"({"properties": {"a": {
        "anyOf": [{"required": ["x"]}, true],
        "required": ["z"],
        "properties": {"b": {"minimum": 5}, "c": {"$ref": "#/$defs/n"}}}},
        "$defs": {"n": {"oneOf": [{"type": "integer"}, {"minimum": 0}]}}})")).value()).value();
    auto errors = s.validate(json::parse(string(R"({"a": {"b": 1, "c": 3}})")).value());
    ASSERT_EQ(errors.size(), 3u);
    EXPECT_EQ(errors[0].instance_location, "/a");
    EXPECT_EQ(errors[0].keyword_location, "/properties/a/required");
    EXPECT_EQ(errors[0].absolute_location, "https://schema.invalid/root.json#/properties/a/required");
    EXPECT_EQ(errors[1].instance_location, "/a/b");
    EXPECT_EQ(errors[1].keyword_location, "/properties/a/properties/b/minimum");
    EXPECT_EQ(errors[1].absolute_location, "https://schema.invalid/root.json#/properties/a/properties/b/minimum");
    // 3 matches both subschemas of oneOf: their (no) violations dropped, oneOf's own
    EXPECT_EQ(errors[2].instance_location, "/a/c");
    EXPECT_EQ(errors[2].keyword_location, "/properties/a/properties/c/$ref/oneOf");
    EXPECT_EQ(errors[2].absolute_location, "https://schema.invalid/root.json#/$defs/n/oneOf");
}

namespace {
    // A schema of n resources in $defs, each with an $id, a $dynamicAnchor,
    // four properties (one a $ref to the next resource, one a $dynamicRef)
    // and a required list: a unit of the compile's indexes (the nodes, the
    // node index, the $ref cache, the dynamic names), the numbers of one width
    json defs_schema(size_t n) {
        std::string t = R"({"$schema":"https://json-schema.org/draft/2020-12/schema","$id":"https://example.com/root","$dynamicAnchor":"node","type":"object","properties":{"first":{"$ref":"#/$defs/d00000"}},"$defs":{)";
        char id[16];
        char next[16];
        for (size_t d = 0; d < n; ++d) {
            std::snprintf(id, sizeof id, "%05zu", d);
            std::snprintf(next, sizeof next, "%05zu", (d + 1) % n);
            t += std::string(d ? ",\"d" : "\"d") + id + R"(":{"$id":"https://example.com/d)" + id +
                 R"(","$dynamicAnchor":"node","type":"object","properties":{"a":{"type":"integer","minimum":0},"b":{"type":"string","maxLength":40},"c":{"$ref":"https://example.com/d)" +
                 next + R"("},"e":{"$dynamicRef":"#node"}},"required":["a"]})";
        }
        t += "}}";
        return json::parse(sgcl::string(t)).value();
    }
}

// A compiled schema keeps its indexes in managed memory, as its state
// (DESIGN 919): the node index, the $ref cache and the dynamic names, so that
// a schema let go of keeps nothing the collector's trigger does not count.
// On 89c774d75 they were plain: 22 416 B a schema of 50 resources (12.6 KB of text)
TEST(JsonSchema_Tests, ACompiledSchemaKeepsItsIndexesInManagedMemory) {
    const json schema = defs_schema(50);
    EXPECT_LT(plain_bytes_per_object("json_schema of 50 resources", 50, [&](size_t) { return json_schema::compile(schema).value(); }), 256.0);
}

// The managed memory a compile takes a resource (Debug, which counts managed
// memory, a block until its collection: the peak is what was allocated), a
// unit of about 260 bytes of text: five schema objects of keywords, a node of
// 40 bytes each and 24 a keyword's value (DESIGN 955) in lists grown by
// doubling, the resource's URI (once, in the list and its index), its
// anchors' table and places, the $ref cache's and the node index's entries,
// the dynamic names. Measured (the final code) 2846.5 B a resource, peak and
// allocated (18 837.2 on eeeb2bc11, a node of 1 KB each); the bound about
// 20 % above
TEST(JsonSchema_Tests, ACompilesMemoryAResource) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto compiled = [](const json& s) { return bool(json_schema::compile(s)); };
    EXPECT_MEMORY_LINEAR(defs_schema, compiled,
                         memory_linearity::Options{.n = 256, .peak_per_unit = 3400, .allocated_per_unit = 3400, .which = memory_linearity::memory::managed});
}

namespace {
    // A schema of n subschemas in allOf, each the item: {"x":0} (an object of
    // no keyword, 8 bytes of text with its comma) or {"type":"null"} (one, 16)
    json all_of_schema(size_t n, std::string_view item) {
        std::string t = R"({"allOf":[)";
        for (size_t i = 0; i < n; ++i) {
            if (i) {
                t += ',';
            }
            t += item;
        }
        t += "]}";
        return json::parse(sgcl::string(t)).value();
    }
}

// The managed memory a compile takes a schema object (DESIGN 955; Debug, a
// block counted until its collection): its node and its keywords' values,
// the node index's entry, every list grown by doubling. A node held a slot of
// every keyword (41 of a 24-byte json and the pattern: 1008 bytes) in a list
// whose doublings a compile leaves to the collector, and each object's
// lookups of $schema, $id, $anchor, ... made a managed string of each name:
// on eeeb2bc11 2338.3 B an object of either kind (peak and allocated, 10
// allocations each), 292 and 146 bytes a byte of their text, past the
// fuzzing's 64 (the finding of 2026-11-01: 1.47 MB managed of 6877 bytes).
// Now a node of 40 bytes (none for an object of no keyword, which shares the
// node of none) and 24 bytes a keyword's value, the names looked up by views:
// measured (the final code) 61.1 B an object of no keyword (its node index
// entry; 7.6 B a byte) and 257.7 B one of a keyword (16.1 B a byte); the
// bounds about 25 % above
TEST(JsonSchema_Tests, ACompilesMemoryASchemaObject) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto compiled = [](const json& s) { return bool(json_schema::compile(s)); };
    EXPECT_MEMORY_LINEAR([](size_t n) { return all_of_schema(n, R"({"x":0})"); }, compiled,
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 76, .allocated_per_unit = 76, .which = memory_linearity::memory::managed});
    EXPECT_MEMORY_LINEAR([](size_t n) { return all_of_schema(n, R"({"type":"null"})"); }, compiled,
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 320, .allocated_per_unit = 320, .which = memory_linearity::memory::managed});
}

namespace {
    // A schema whose $id is a URI of l bytes and n subschemas in allOf, each
    // the item: a base copied for every one of them costs l x n
    json long_base_schema(size_t l, size_t n, std::string_view item, std::string_view id_end = "") {
        std::string t = R"({"$id":"https://x/)" + std::string(l, 'a') + std::string(id_end) + R"(","$defs":{"a":true},"allOf":[)";
        for (size_t i = 0; i < n; ++i) {
            if (i) {
                t += ',';
            }
            t += item;
        }
        t += "]}";
        return json::parse(sgcl::string(t)).value();
    }

    // n relative $ids "b<i>" under a base of l bytes ending in '/': each
    // resolves to a URI of the base's length and more
    json relative_ids_schema(size_t l, size_t n) {
        std::string t = R"({"$id":"https://x/)" + std::string(l, 'a') + R"(/","allOf":[)";
        for (size_t i = 0; i < n; ++i) {
            t += (i ? ",{\"$id\":\"b" : "{\"$id\":\"b") + std::to_string(i) + "\"}";
        }
        t += "]}";
        return json::parse(sgcl::string(t)).value();
    }

    double thread_seconds() {
        timespec t {};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
    }
}

// A $ref of a fragment alone is looked up in its base's resource by the
// base's place in the compiled schema's list, never resolved into a URI of
// the base's length (DESIGN 955): the bytes a compile allocates a $ref
// under a base of 256 KiB, unmanaged (counted in Release and Debug). On
// eeeb2bc11 each $ref resolved a URI of the base's length, a std::string,
// and hashed it: 278 720 B allocated a $ref. Measured (the final code) 0 B of peak and 256 B
// allocated a $ref; the bounds 1 KiB, against the 256 KiB of a copy of the
// base
TEST(JsonSchema_Tests, ACompileCopiesNoBaseAReference) {
    auto compiled = [](const json& s) { return bool(json_schema::compile(s)); };
    EXPECT_MEMORY_LINEAR([](size_t n) { return long_base_schema(size_t(256) << 10, n, R"({"$ref":"#/$defs/a"})"); }, compiled,
                         memory_linearity::Options{.n = 64, .peak_per_unit = 1024, .allocated_per_unit = 1024, .which = memory_linearity::memory::unmanaged});
}

// The time of a compile and a validation does not grow with the base's
// length times the references (DESIGN 955): the validator compares a level's
// base and resource with a $ref's and the scope's by their places in the
// list, and reads a node's $id resolved at compile. A schema of 25 000
// {"$ref":"#/$defs/a"} under an $id of 32 KiB and of 512 KiB (1 MiB of text),
// compiled and validated, the CPU time of this thread (the least of three
// runs each) in a ratio of the two: the work a $ref is the same, so the
// ratio is about 1. On eeeb2bc11 a compile resolved and hashed the base a
// $ref and a validation compared it a level (1877 and 640 ms against 21 and
// 4 ms at 512 KiB and 10 bytes, Release): 190.5 and 2488.8 ms here, a ratio
// of 13.1. Measured (the final code, Release) 14.7 and 15.3 ms, a ratio of
// 1.04. The bound 4: a defect
// of the kind, the base's length in the work, makes the ratio about 16
TEST(JsonSchema_Tests, AReferenceCostsNoTimeOfItsBasesLength) {
    const json null_value;
    auto cost = [&](size_t l) {
        const json s = long_base_schema(l, 25000, R"({"$ref":"#/$defs/a"})");
        double least = 1e9;
        for (int run = 0; run < 3; ++run) {
            const double t0 = thread_seconds();
            auto c = json_schema::compile(s);
            EXPECT_TRUE(c && c->valid(null_value));
            least = std::min(least, thread_seconds() - t0);
        }
        return least;
    };
    const double small = cost(size_t(32) << 10);
    const double large = cost(size_t(512) << 10);
    RecordProperty("cpu_ms_32k", std::to_string(small * 1e3));
    RecordProperty("cpu_ms_512k", std::to_string(large * 1e3));
    EXPECT_LT(large / small, 4.0) << small * 1e3 << " ms at 32 KiB, " << large * 1e3 << " ms at 512 KiB";
}

// The compile's budget of URIs (DESIGN 955): the URIs it resolves are held to
// 32 bytes a byte of the schema's $id, $ref and $dynamicRef strings and of
// the base URIs, and 64 KiB; past it the compile fails with limit_exceeded.
// n relative $ids under a base of 64 KiB each resolve to a URI of the base's
// length, which the compiled schema kept (on eeeb2bc11 105 KB of text, a
// base of 100 KB and 400 of them, held 56 MB). By the rule (derived by hand:
// a budget of 64 KiB + 32 x 32 of the document's base URI + 32 x 65 547 of
// the root's $id + 32 x the length of each "b<i>", the root's resolution
// 65 547 bytes and each $id's 65 547 + its length) 32 of them pass and the
// 33rd is refused. A legitimate schema of the shape, a 40-byte base and 400
// relative $ids each a resource with a $ref, resolves 17 130 bytes (40 the
// root's, 41 to 43 an $id's; a fragment alone resolves nothing) against a
// budget of 333 120 (64 KiB, 32 x 40 of the root's $id, 32 x 32 of the
// document's base URI, 32 x 19 to 21 of each $id and $ref) and compiles
TEST(JsonSchema_Tests, ACompileRefusesUrisPastItsBudget) {
    auto refused = json_schema::compile(relative_ids_schema(size_t(64) << 10, 400));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), errc::limit_exceeded);
    EXPECT_NE(refused.error().message().as_string_view().find("32 bytes a byte"), std::string_view::npos) << refused.error().message().as_string_view();
    // the bound's edge: 32 such $ids pass, 33 do not
    auto edge = json_schema::compile(relative_ids_schema(size_t(64) << 10, 32));
    EXPECT_TRUE(edge) << (edge ? std::string() : std::string(edge.error().message().as_string_view()));
    auto past = json_schema::compile(relative_ids_schema(size_t(64) << 10, 33));
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), errc::limit_exceeded);
    std::string t = R"({"$id":"https://example.com/schemas/v1/root.json","$defs":{)";
    for (int i = 0; i < 400; ++i) {
        t += (i ? ",\"d" : "\"d") + std::to_string(i) + R"(":{"$id":"item)" + std::to_string(i) + R"(.json","$ref":"#/$defs/x","$defs":{"x":true}})";
    }
    t += "}}";
    auto legit = json_schema::compile(json::parse(sgcl::string(t)).value());
    EXPECT_TRUE(legit) << (legit ? std::string() : std::string(legit.error().message().as_string_view()));
}

// The memory a relative $id under a base of 64 KiB adds to a compile (Debug,
// managed): nothing past the budget, where each kept a URI of the base's
// length (on eeeb2bc11 133 521.3 B a $id, Debug). Measured (the final code)
// 0 B a $id (below the meter's resolution of 1 KiB at n = 256: the compile
// stops at the 33rd $id); the bounds 256 B a $id
TEST(JsonSchema_Tests, ACompileKeepsNoUriAnIdPastItsBudget) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto compiled = [](const json& s) { return bool(json_schema::compile(s)); };
    EXPECT_MEMORY_LINEAR([](size_t n) { return relative_ids_schema(size_t(64) << 10, n); }, compiled,
                         memory_linearity::Options{.n = 256, .peak_per_unit = 256, .allocated_per_unit = 256, .which = memory_linearity::memory::managed});
}

// A cycle of references that reads nothing is reported once while its target
// is open on the instance (DESIGN 955): k {"$ref": "#"} in the root's allOf
// each enter the root again, where each of the k closes the cycle; the
// first closing reports it, the others add nothing (the value is invalid
// either way). On eeeb2bc11 every closing reported: k^2 violations (250 000
// of k = 500; 1 000 000, 188 MB of managed memory, of k = 1000, 12 KB of
// text). Now k, and the memory of validate() a reference linear: measured
// (the final code, Debug) 217.0 B a reference at k = 200 and 800 (its
// violation's four strings and the vector's share); the bound 270 B. The
// time stays k^2 (each of the k entries walks the root's k references,
// the closings reporting nothing), which the work budget bounds
// (AFanOutStopsAtItsWorkBudget). max_violations raised past k: the k
// violations are what is counted
TEST(JsonSchema_Tests, ACycleOfReferencesIsReportedOnceWhileItsTargetIsOpen) {
    const json null_value;
    json_schema::options many;
    many.max_violations = 1000;
    many.work_budget = UINT64_MAX;   // the walk is k^2: 251 001 steps at k = 500, past the default 16 a unit (about 160 000)
    for (size_t k : {size_t(125), size_t(500)}) {
        const json_schema s = json_schema::compile(all_of_schema(k, R"({"$ref":"#"})"), many).value();
        EXPECT_FALSE(s.valid(null_value));
        const auto v = s.validate(null_value);
        ASSERT_EQ(v.size(), k);
        EXPECT_EQ(v[0].keyword_location.as_string_view(), "/allOf/0/$ref/allOf/0/$ref");
        EXPECT_EQ(v[k - 1].keyword_location.as_string_view(), "/allOf/" + std::to_string(k - 1) + "/$ref/allOf/0/$ref");
    }
    // a closing whose violation an applicator dropped (not reverses it)
    // leaves the next closing to report
    const json_schema dropped = json_schema::compile(j(R"({"$ref": "#/$defs/x", "$defs": {"x": {"allOf": [{"not": {"$ref": "#/$defs/x"}}, {"$ref": "#/$defs/x"}]}}})")).value();
    EXPECT_FALSE(dropped.valid(null_value));
    const auto v = dropped.validate(null_value);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].keyword_location.as_string_view(), "/$ref/allOf/1/$ref");
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    // the walk k^2 at 4k = 800 (641 601 schema objects) passes the default
    // work budget (about 425 000 there): the memory of the violations is
    // measured without it
    json_schema::options unbounded;
    unbounded.work_budget = UINT64_MAX;
    unbounded.max_violations = SIZE_MAX;
    EXPECT_MEMORY_LINEAR([&](size_t k) { return json_schema::compile(all_of_schema(k, R"({"$ref":"#"})"), unbounded).value(); },
                         [&](const json_schema& s) { return s.validate(null_value).size(); },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 270, .allocated_per_unit = 270, .which = memory_linearity::memory::managed});
}

namespace {
    // A fan-out that passes (DESIGN 955): the root's allOf of k {"$ref":
    // "#/$defs/a"}, a's allOf of k {"$ref": "#/$defs/b"}, b true. A
    // validation enters the root, its k items and a k times, a's k items
    // and b k^2 times: 1 + 2k + 2k^2 schema objects (counted by hand from
    // the walk: a schema object, the boolean b among them, a step)
    json fan_out_schema(size_t k) {
        std::string t = R"({"allOf":[)";
        for (size_t i = 0; i < k; ++i) {
            t += i ? R"(,{"$ref":"#/$defs/a"})" : R"({"$ref":"#/$defs/a"})";
        }
        t += R"(],"$defs":{"a":{"allOf":[)";
        for (size_t i = 0; i < k; ++i) {
            t += i ? R"(,{"$ref":"#/$defs/b"})" : R"({"$ref":"#/$defs/b"})";
        }
        t += R"(]},"b":true}})";
        return json::parse(sgcl::string(t)).value();
    }

    // the work budget's stop, not max_violations'
    bool stopped_by_budget(const vector<json_schema::violation>& v) {
        return !v.empty() && v.back().code == errc::limit_exceeded && v.back().message.as_string_view().find(" steps against a work budget of ") != std::string_view::npos;
    }
}

// A validation runs under a work budget (DESIGN 955): 16 steps a unit of
// the schema and the instance (a unit a value and a byte of each string
// and key), and 65 536 (64 until fix round 3), a step a schema object
// entered. The fan-out of k = 200 enters 80 401 of a budget of 161 920
// and is valid; the one of 4k = 800 would enter 1 281 601 (16 times as
// many: counted, not timed) against 449 920 (recorded budget_small,
// budget_large) and stops at the schema object past its budget, the
// last violation a limit_exceeded that names both, valid() false. On
// eeeb2bc11 both ran to their end (no stop: the 4k validation valid)
TEST(JsonSchema_Tests, AFanOutStopsAtItsWorkBudget) {
    const json null_value;
    using sgcl::encoding::detail::JsonSchemaValidator;
    const size_t k = 200;
    const json_schema small = json_schema::compile(fan_out_schema(k)).value();
    const json_schema large = json_schema::compile(fan_out_schema(4 * k)).value();
    const uint64_t steps_small = JsonSchemaValidator::steps_of(small, null_value, false);
    const uint64_t steps_large = JsonSchemaValidator::steps_of(large, null_value, false);
    EXPECT_EQ(steps_small, 1 + 2 * k + 2 * k * k);
    EXPECT_EQ(steps_large, 1 + 8 * k + 32 * k * k);
    EXPECT_EQ(JsonSchemaValidator::steps_of(small, null_value, true), steps_small);   // the same walk collecting
    const uint64_t budget_small = small.work_budget(null_value);
    const uint64_t budget_large = large.work_budget(null_value);
    RecordProperty("budget_small", std::to_string(budget_small));
    RecordProperty("budget_large", std::to_string(budget_large));
    ASSERT_LT(steps_small, budget_small);
    ASSERT_GT(steps_large, budget_large);
    EXPECT_TRUE(small.valid(null_value));
    EXPECT_TRUE(small.validate(null_value).empty());
    EXPECT_FALSE(large.valid(null_value));
    const auto v = large.validate(null_value);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].code, errc::limit_exceeded);
    EXPECT_EQ(v[0].message.as_string_view(), "the validation stopped: " + std::to_string(budget_large + 1) + " steps against a work budget of " +
                                                  std::to_string(budget_large) + " (16 a unit of the schema and the instance, and 65536)");
    EXPECT_EQ(v[0].instance_location.as_string_view(), "");
    EXPECT_NE(v[0].keyword_location.as_string_view().find("/$ref"), std::string_view::npos) << v[0].keyword_location.as_string_view();
}

namespace {
    // k {"$ref": "#/$defs/d"} under the root's allOf, d the given schema
    json ref_fan_schema(size_t k, std::string_view d) {
        std::string t = R"({"allOf":[)";
        for (size_t i = 0; i < k; ++i) {
            t += i ? R"(,{"$ref":"#/$defs/d"})" : R"({"$ref":"#/$defs/d"})";
        }
        t += R"(],"$defs":{"d":)" + std::string(d) + "}}";
        return json::parse(sgcl::string(t)).value();
    }

    // an array of the n integers from 0, or n copies of one
    json integers(size_t n, optional<size_t> each = nullopt) {
        std::string t = "[";
        for (size_t i = 0; i < n; ++i) {
            t += (i ? "," : "") + std::to_string(each ? *each : i);
        }
        return json::parse(sgcl::string(t + "]")).value();
    }

    // an enum of the m integers from 0 under items
    json items_enum_schema(size_t m) {
        std::string t = R"({"items":{"enum":[)";
        for (size_t i = 0; i < m; ++i) {
            t += (i ? "," : "") + std::to_string(i);
        }
        return json::parse(sgcl::string(t + "]}}")).value();
    }
}

// The work budget counts a keyword's work over the value where it is done
// (DESIGN 955, fix round 3), counted, not timed. An enum past 16 values is
// looked up by the compile's index of its values' hashes: n items of the
// last of m values take 1 + 3n steps (the root, and an item's schema
// object, its hash and the one pair compared), the same for 4m values,
// four times the items' for 4n; 16 values inline compare up to the match.
// On 79748dd73 only schema objects were counted (1 + n) and the m values
// compared linearly: 100 000 values against 150 000 items 69.5 s there,
// the shape below (20 000 against 30 000) about 2.8 s a run (this test
// 8.4 s there, its three runs of it)
TEST(JsonSchema_Tests, AnEnumCostsItsLookupNotItsValues) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const size_t m = 1000;
    const size_t n = 1000;
    const json_schema e_m = json_schema::compile(items_enum_schema(m)).value();
    const json_schema e_4m = json_schema::compile(items_enum_schema(4 * m)).value();
    const json last_n = integers(n, m - 1);
    const json last_4n = integers(4 * n, m - 1);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_m, last_n, false), 1 + 3 * n);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_4m, last_n, false), 1 + 3 * n);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_m, last_4n, false), 1 + 12 * n);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_m, last_n, true), 1 + 3 * n);
    EXPECT_TRUE(e_m.valid(last_n));
    EXPECT_TRUE(e_4m.valid(last_4n));
    // a value outside: its hash finds nothing, nothing compared (every
    // item's walk collecting; valid() ends at the first)
    const json outside = integers(n, 4 * m);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_m, outside, true), 1 + 2 * n);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_m, outside, false), 3u);
    EXPECT_FALSE(e_m.valid(outside));
    // 16 values inline: the last compared after the other 15
    const json_schema e_16 = json_schema::compile(items_enum_schema(16)).value();
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_16, integers(n, 15), false), 1 + 17 * n);
    EXPECT_EQ(JsonSchemaValidator::steps_of(e_16, integers(n, 0), false), 1 + 2 * n);
    // equal values of other spellings find each other through the index
    // (numbers hash by their double: 999.0 is 999), strings by their bytes
    EXPECT_TRUE(e_m.valid(j("[999.0, 0, 1e2]")));
    const json_schema strs = json_schema::compile(j(R"({"enum": ["a","b","c","d","e","f","g","h","i","j","k","l","m","n","o","p","q",{"x":[1]}]})")).value();
    EXPECT_TRUE(strs.valid(j(R"("q")")));
    EXPECT_TRUE(strs.valid(j(R"({"x":[1.0]})")));
    EXPECT_FALSE(strs.valid(j(R"("r")")));
    EXPECT_FALSE(strs.valid(j(R"({"x":[2]})")));
    // the reviewer's shape, smaller: 20 000 equal values and one more
    // against 30 000 items of the one more, under the default budget
    std::string t = R"({"items":{"enum":[)";
    for (size_t i = 0; i < 20000; ++i) {
        t += "0,";
    }
    const json_schema many = json_schema::compile(json::parse(sgcl::string(t + "1]}}")).value()).value();
    const json ones = integers(30000, 1);
    EXPECT_EQ(JsonSchemaValidator::steps_of(many, ones, false), 1 + 3 * 30000u);
    EXPECT_TRUE(many.valid(ones));
    EXPECT_TRUE(many.validate(ones).empty());
}

// uniqueItems charges twice the array's units an entry (DESIGN 955, fix
// round 3): k references to {"uniqueItems": true} over n distinct
// integers take 1 + 2k + 2k(n + 1) steps (the root, the k references and
// k entries of the definition, and each one's check), n against 4n four
// times the checks'. The fan of 200 over 20 000 (8 million steps) stops
// at its budget (about 450 000) instead of running its 200 checks; on
// 79748dd73 it took 401 steps and ran to its end, valid
TEST(JsonSchema_Tests, AUniqueItemsFanStopsAtItsWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const json_schema fan = json_schema::compile(ref_fan_schema(10, R"({"uniqueItems":true})")).value();
    const json n_items = integers(1000);
    const json n4_items = integers(4000);
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, n_items, false), 1 + 2 * 10 + 2 * 10 * 1001u);
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, n4_items, false), 1 + 2 * 10 + 2 * 10 * 4001u);
    EXPECT_TRUE(fan.valid(n4_items));
    EXPECT_FALSE(fan.valid(integers(1000, 7)));
    const json_schema wide = json_schema::compile(ref_fan_schema(200, R"({"uniqueItems":true})")).value();
    const json items = integers(20000);
    ASSERT_GT(1 + 2 * 200 + 2 * 200 * 20001u, wide.work_budget(items));   // the steps by the formula above
    EXPECT_FALSE(wide.valid(items));
    const auto v = wide.validate(items);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(stopped_by_budget(v));
    EXPECT_TRUE(v[0].keyword_location.as_string_view().ends_with("/$ref/uniqueItems")) << v[0].keyword_location.as_string_view();
}

// uniqueItems over an array without wide numbers sorts the items by hash
// (DESIGN 955, fix round 3); an array with one (a number past 2^53, or
// kept as text) takes the general loop. Both name the same pair: arrays
// drawn from a pool of values equal across kinds (3 and 3.0, [1] and
// [1.0], objects in another order) give the same violation with a wide
// number appended that equals none of them, and none without a duplicate
TEST(JsonSchema_Tests, UniqueItemsNamesTheSamePairOnBothPaths) {
    const json_schema s = json_schema::compile(j(R"({"uniqueItems": true})")).value();
    const char* pool[] = {"0", "1", "2", "3", "3.0", "-0", "0.0", "1e0", "\"a\"", "\"b\"", "\"3\"", "[1]", "[1.0]", "[]", "{}",
                          R"({"a":1,"b":2})", R"({"b":2,"a":1})", R"({"a":1})", "true", "false", "null", "[[1],{}]"};
    constexpr size_t Pool = sizeof(pool) / sizeof(pool[0]);
    uint64_t r = 0x9e3779b97f4a7c15u;
    auto next = [&] {
        r = r * 6364136223846793005u + 1442695040888963407u;
        return size_t(r >> 33);
    };
    size_t with_duplicate = 0;
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = 1 + next() % 24;
        std::string t = "[";
        for (size_t i = 0; i < n; ++i) {
            t += std::string(i ? "," : "") + pool[next() % Pool];
        }
        const json plain = json::parse(sgcl::string(t + "]")).value();
        const json wide = json::parse(sgcl::string(t + ",18446744073709551615]")).value();
        const auto a = s.validate(plain);
        const auto b = s.validate(wide);
        ASSERT_EQ(a.size(), b.size()) << t;
        if (!a.empty()) {
            ++with_duplicate;
            EXPECT_EQ(a[0].message.as_string_view(), b[0].message.as_string_view()) << t;
        }
        EXPECT_EQ(s.valid(plain), a.empty()) << t;
    }
    EXPECT_GT(with_duplicate, 1000u);   // most draws repeat a value; both kinds reached
    EXPECT_LT(with_duplicate, 3000u);
    // the pair: the first item with an equal one before it
    EXPECT_EQ(s.validate(j("[5, 1, 2, 1.0, 2, 5]"))[0].message.as_string_view(), "items 1 and 3 are equal");
    EXPECT_EQ(s.validate(j("[5, 1, 2, 1.0, 2, 5, 18446744073709551615]"))[0].message.as_string_view(), "items 1 and 3 are equal");
    EXPECT_TRUE(s.valid(j("[1, 2, 3, 18446744073709551615, 9007199254740993]")));
    EXPECT_FALSE(s.valid(j("[9007199254740993, 9007199254740993]")));
}

// The string keywords charge their bytes (DESIGN 955, fix round 3):
// maxLength and minLength 1 + bytes/64 an entry, an asserted format 1 +
// bytes/8 (pattern: APatternIsChargedTheStepsOfItsRun). k references to {"maxLength": ...}
// over a string of L bytes take 1 + 2k + k(1 + L/64) steps; the fan of
// 16 000 over 256 KiB (65 million) stops at its budget (about 9.8 million);
// on 79748dd73 it took 32 001 steps and ran its 16 000 counts of the code
// points, valid
TEST(JsonSchema_Tests, AStringKeywordFanStopsAtItsWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const json_schema fan = json_schema::compile(ref_fan_schema(10, R"({"maxLength":1000000})")).value();
    const json small = json(sgcl::string(std::string(6400, 'a')));
    const json large = json(sgcl::string(std::string(25600, 'a')));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, small, false), 1 + 2 * 10 + 10 * (1 + 100u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, large, false), 1 + 2 * 10 + 10 * (1 + 400u));
    const json_schema min = json_schema::compile(ref_fan_schema(10, R"({"minLength":1})")).value();
    EXPECT_EQ(JsonSchemaValidator::steps_of(min, large, false), 1 + 2 * 10 + 10 * (1 + 400u));
    json_schema::options asserted;
    asserted.format_assertion = true;
    const json_schema fmt = json_schema::compile(ref_fan_schema(10, R"({"format":"email"})"), asserted).value();
    EXPECT_EQ(JsonSchemaValidator::steps_of(fmt, small, true), 1 + 2 * 10 + 10 * (1 + 800u));   // no email: collecting, each entry checks
    const json_schema wide = json_schema::compile(ref_fan_schema(16000, R"({"maxLength":1000000})")).value();
    const json text = json(sgcl::string(std::string(256 * 1024, 'a')));
    ASSERT_GT(1 + 2 * 16000 + 16000 * (1 + 4096u), wide.work_budget(text));   // the steps by the formula above
    EXPECT_FALSE(wide.valid(text));
    const auto v = wide.validate(text);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(stopped_by_budget(v));
}

namespace {
    // ^(c0|c1|...)$ of the n alternatives words(i), and the m items of an
    // array drawn from them (i * 97 mod n)
    template<class W>
    std::pair<json, json> alternation(size_t n, size_t m, W words) {
        std::string p = "^(";
        for (size_t i = 0; i < n; ++i) {
            p += (i ? "|" : "") + words(i);
        }
        p += ")$";
        std::string t = "[";
        for (size_t i = 0; i < m; ++i) {
            t += (i ? ",\"" : "\"") + words(i * 97 % n) + "\"";
        }
        json schema = json::parse(sgcl::string(R"({"items":{"pattern":")" + p + "\"}}")).value();
        return {schema, json::parse(sgcl::string(t + "]")).value()};
    }

    // the steps of a regex's run, as the engine counts them
    // (Regex_Tests.ACountedSearchCountsTheStepsItTakes counts them by hand)
    uint64_t run_steps(const txt::regex& re, std::string_view text) {
        return txt::detail::RegexAccess::contains(re, text, ~uint64_t(0)).steps;
    }
}

// A pattern is charged the steps of its run (DESIGN 955, fix round 5): a step
// and one for every 64 bytes, and one for every 32 steps the machine took,
// not, as in round 3, its program's work on every code point, which stopped
// legitimate values checked once against a long alternation. 249 two-letter
// codes (a pattern of 750 bytes) against 50 000 of them: each item a schema
// object entered and the pattern's 1 + steps/32, about 27 steps of the
// budget's 48 (3 units a code); on a94230271 the validation stopped at /19510 ("2477898
// steps against a work budget of 2477792"). 100 words of seven letters against
// 20 000 of them valid as well (stopped at /6646 on a94230271)
TEST(JsonSchema_Tests, APatternIsChargedTheStepsOfItsRun) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    auto code = [](size_t i) { return std::string{char('A' + i / 26), char('A' + i % 26)}; };
    const auto [cc_schema, codes] = alternation(249, 50000, code);
    const json_schema cc = json_schema::compile(cc_schema).value();
    EXPECT_TRUE(cc.valid(codes));
    EXPECT_TRUE(cc.validate(codes).empty());
    // the steps by the charges: the root, then each item entered and its run
    const auto re = txt::regex::compile(cc_schema["items"]["pattern"].as_string()).value();
    uint64_t want = 1;
    for (size_t i = 0; i < codes.size(); ++i) {
        want += 1 + 1 + run_steps(re, codes[i].as_string().as_string_view()) / 32;
    }
    const uint64_t steps = JsonSchemaValidator::steps_of(cc, codes, false);
    EXPECT_EQ(steps, want);
    // the share of the budget: printed 0.54 (1 346 988 of 2 477 792)
    const double share = double(steps) / double(cc.work_budget(codes));
    std::printf("[ the codes ] %llu steps of %llu: %.2f\n", (unsigned long long)steps, (unsigned long long)cc.work_budget(codes), share);
    EXPECT_LT(share, 0.6);
    auto word = [](size_t i) {
        char w[8];
        std::snprintf(w, sizeof w, "w%03zuxyz", i);
        return std::string(w);
    };
    const auto [words_schema, words] = alternation(100, 20000, word);
    const json_schema ws = json_schema::compile(words_schema).value();
    EXPECT_TRUE(ws.valid(words));
    EXPECT_TRUE(ws.validate(words).empty());
    const double words_share = double(JsonSchemaValidator::steps_of(ws, words, false)) / double(ws.work_budget(words));
    std::printf("[ the words ] %.2f of the budget\n", words_share);   // printed 0.18
    EXPECT_LT(words_share, 0.25);
}

// A fan-out of a pattern over one long string is still charged its real
// work, k runs of L bytes: k references to {"pattern": "([a-c]{5}){5}[d-z]"}
// over L - 1 a's and a d take 1 + 2k + k(1 + L/64 + steps/32), the run's
// steps four times as many at 4L; 2000 references over 256 KiB, a value
// they all accept, stop at their budget. On
// a94230271 the charge was 1 + L x work/16 a reference
TEST(JsonSchema_Tests, APatternFanStopsAtItsWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    constexpr std::string_view pattern = "([a-c]{5}){5}[d-z]";
    const json_schema fan = json_schema::compile(ref_fan_schema(10, R"({"pattern":"([a-c]{5}){5}[d-z]"})")).value();
    const auto re = txt::regex::compile(sgcl::string(pattern.data(), pattern.size())).value();
    const std::string small = std::string(6399, 'a') + "d", large = std::string(25599, 'a') + "d";   // matched at the end
    const uint64_t r = run_steps(re, small), r4 = run_steps(re, large);
    EXPECT_GT(r4, 4 * r - r / 50);   // linear in the text: the work of every position
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, json(sgcl::string(small)), false), 1 + 2 * 10 + 10 * (1 + 100 + r / 32));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, json(sgcl::string(large)), false), 1 + 2 * 10 + 10 * (1 + 400 + r4 / 32));
    EXPECT_TRUE(fan.valid(json(sgcl::string(small))));
    const json_schema wide = json_schema::compile(ref_fan_schema(2000, R"({"pattern":"([a-c]{5}){5}[d-z]"})")).value();
    const json text = json(sgcl::string(std::string(256 * 1024 - 1, 'a') + "d"));
    EXPECT_GT(2000 * (run_steps(re, text.as_string().as_string_view()) / 32), wide.work_budget(text));
    const auto v = wide.validate(text);
    ASSERT_FALSE(v.empty());
    EXPECT_TRUE(stopped_by_budget(v));
    EXPECT_TRUE(v.back().keyword_location.as_string_view().ends_with("/pattern")) << v.back().keyword_location.as_string_view();
    EXPECT_FALSE(wide.valid(text));
}

// The scan to where a pattern's match may begin is charged by the run every
// match contains (fix round 6, re-review 5's R5-1): the search compares a
// candidate place byte by byte, up to the run's length, outside the machine's
// steps. A 64-byte literal that begins and ends with 'a' (62 a's, a b, an a)
// over 1 MiB of a's makes every place a candidate and compares 62 bytes at
// each; the charge is 1 + bytes x 65/64, at least bytes x 62/64. On
// 91a5e7537 it was 1 + bytes/64 (16 385 of 16 384 places' 62 compares, 21 ms
// in Release against the 140 ns a step the page gives). A run of one byte (a
// memchr) and none keep 1 + bytes/64
TEST(JsonSchema_Tests, APatternsScanIsChargedByItsRequiredRun) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const std::string literal = std::string(62, 'a') + "ba";
    ASSERT_EQ(literal.size(), 64u);
    const auto re = txt::regex::compile(sgcl::string(literal)).value();
    ASSERT_EQ(txt::detail::RegexAccess::required_size(re), 64u);
    const size_t bytes = size_t(1) << 20;
    const json text = json(sgcl::string(std::string(bytes, 'a')));
    const json_schema one = json_schema::compile(j((R"({"pattern":")" + literal + R"("})").c_str())).value();
    const uint64_t steps = JsonSchemaValidator::steps_of(one, text, false);
    EXPECT_GE(steps, uint64_t(bytes) * 62 / 64);
    EXPECT_EQ(steps, 1 + (1 + uint64_t(bytes) * 65 / 64));   // the object, the scan; the machine never starts
    EXPECT_EQ(run_steps(re, text.as_string().as_string_view()), 0u);
    // within the default budget the value is checked: no match, not a stop
    const auto v = one.validate(text);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].code, errc::invalid_value);
    // a one-byte run (memchr) and a pattern with none charge 1 + bytes/64
    const json_schema dash = json_schema::compile(j(R"({"pattern":"x[0-9]"})")).value();
    EXPECT_EQ(txt::detail::RegexAccess::required_size(txt::regex::compile(sgcl::string("x[0-9]")).value()), 1u);
    EXPECT_EQ(JsonSchemaValidator::steps_of(dash, text, false), 1 + (1 + uint64_t(bytes) / 64));
    const json_schema cls = json_schema::compile(j(R"({"pattern":"[x-z]{2}"})")).value();
    EXPECT_EQ(txt::detail::RegexAccess::required_size(txt::regex::compile(sgcl::string("[x-z]{2}")).value()), 0u);
    EXPECT_EQ(JsonSchemaValidator::steps_of(cls, text, false), 1 + (1 + uint64_t(bytes) / 64) + run_steps(txt::regex::compile(sgcl::string("[x-z]{2}")).value(), text.as_string().as_string_view()) / 32);
    // a fan of such references stops at its budget, each charged its scan
    const json_schema fan = json_schema::compile(ref_fan_schema(64, R"({"pattern":")" + literal + R"("})")).value();
    const auto fv = fan.validate(text);
    ASSERT_FALSE(fv.empty());
    EXPECT_TRUE(stopped_by_budget(fv));
    EXPECT_FALSE(fan.valid(text));
}

// format "regex" compiles each string of the instance once a run (DESIGN
// 955, fix round 3): its verdict kept by the node, so k references to
// {"format": "regex"} over one string take 1 + 2k + k(1 + bytes/8) steps
// and the program's units once, where every check compiled it again (about
// 0.8 KB of managed memory each for a short pattern); propertyNames' names,
// one value reused a name at a time, are each compiled once a run too, by
// their member (JsonSchema_Tests.APropertyNameIsCompiledOnceARun)
TEST(JsonSchema_Tests, AFormatRegexCompilesAStringOnce) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    json_schema::options asserted;
    asserted.format_assertion = true;
    const json pattern = json(sgcl::string(std::string(800, 'a')));
    const json_schema one = json_schema::compile(ref_fan_schema(1, R"({"format":"regex"})"), asserted).value();
    const json_schema ten = json_schema::compile(ref_fan_schema(10, R"({"format":"regex"})"), asserted).value();
    const uint64_t units = JsonSchemaValidator::steps_of(one, pattern, false) - (1 + 2 + 1 + 100);   // the program's, charged once
    EXPECT_GT(units, 0u);
    EXPECT_EQ(JsonSchemaValidator::steps_of(ten, pattern, false), 1 + 2 * 10 + 10 * (1 + 100u) + units);
    EXPECT_TRUE(ten.valid(pattern));
    EXPECT_TRUE(ten.validate(pattern).empty());
    // a string that is no pattern: each reference fails, its verdict kept
    const json broken = j(R"("a(")");
    EXPECT_FALSE(ten.valid(broken));
    const auto v = ten.validate(broken);
    ASSERT_EQ(v.size(), 10u);
    for (const auto& x : v) {
        EXPECT_EQ(x.message.as_string_view(), "a string that is no regex");
    }
    // the names of propertyNames, one value reused: each its own verdict
    const json_schema names = json_schema::compile(j(R"({"propertyNames": {"format": "regex"}})"), asserted).value();
    EXPECT_TRUE(names.valid(j(R"({"a+": 1, "b*": 2})")));
    EXPECT_FALSE(names.valid(j(R"({"a+": 1, "(": 2})")));
    EXPECT_FALSE(names.valid(j(R"({"(": 1, "a+": 2})")));
    const auto w = names.validate(j(R"({"a+": 1, "(": 2, "b": 3, "[": 4})"));
    ASSERT_EQ(w.size(), 2u);
    EXPECT_EQ(w[0].instance_location.as_string_view(), "/(");
    EXPECT_EQ(w[1].instance_location.as_string_view(), "/[");
    // items: equal strings in other nodes are each compiled, each verdict theirs
    const json_schema items = json_schema::compile(j(R"({"items": {"format": "regex"}})"), asserted).value();
    EXPECT_TRUE(items.valid(j(R"(["a", "a", "b+"])")));
    const auto x = items.validate(j(R"(["a", "(", "a", "("])"));
    ASSERT_EQ(x.size(), 2u);
    EXPECT_EQ(x[0].instance_location.as_string_view(), "/1");
    EXPECT_EQ(x[1].instance_location.as_string_view(), "/3");
}

namespace {
    // d levels of allOf, each of w references to the level below, the last
    // {"propertyNames": {"format": "regex"}}: w^d checks of every name
    json name_fan_schema(size_t w, size_t d) {
        std::string t = R"({"$ref":"#/$defs/d0","$defs":{)";
        for (size_t l = 0; l < d; ++l) {
            t += "\"d" + std::to_string(l) + R"(":{"allOf":[)";
            for (size_t i = 0; i < w; ++i) {
                t += (i ? "," : "") + std::string(R"({"$ref":"#/$defs/d)") + std::to_string(l + 1) + "\"}";
            }
            t += "]},";
        }
        t += "\"d" + std::to_string(d) + R"(":{"propertyNames":{"format":"regex"}}}})";
        return json::parse(sgcl::string(t)).value();
    }

    json one_name(std::string_view name) {
        return json::parse(sgcl::string("{\"" + std::string(name) + "\":1}")).value();
    }
}

// propertyNames' "format": "regex" keeps a name's verdict by its member for
// the run, as a string value's is kept by its node (DESIGN 1378): a fan-out
// of n checks of one name charges 1 + bytes/8 steps a check and the
// program's units once, where every check compiled the name again (828 B
// of managed memory a check of "a", Debug; 18.4 MB for an input of 1 558
// bytes in json_schema's harness, the seeds ref-fan-out-of-property-names-*). Steps
// counted (JsonSchemaValidator::steps_of): a name of 800 bytes against one
// of 1 differs by 100 steps a check (800 / 8 against 1 / 8) and by its
// program's units once a run; on 722e5efc8, by the units every check
TEST(JsonSchema_Tests, APropertyNameIsCompiledOnceARun) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    json_schema::options asserted;
    asserted.format_assertion = true;
    const json long_name = one_name(std::string(800, 'a'));
    const json short_name = one_name("a");
    auto delta = [&](const json_schema& s) {
        return JsonSchemaValidator::steps_of(s, long_name, false) - JsonSchemaValidator::steps_of(s, short_name, false);
    };
    const json_schema one = json_schema::compile(name_fan_schema(1, 1), asserted).value();
    const uint64_t once = delta(one);   // 100 steps and the units of the long name's program
    EXPECT_GT(once, 100u);
    const json_schema n = json_schema::compile(name_fan_schema(4, 3), asserted).value();     // 64 checks
    const json_schema n8 = json_schema::compile(name_fan_schema(8, 3), asserted).value();    // 512 checks
    EXPECT_EQ(delta(n), once + 63 * 100u);
    EXPECT_EQ(delta(n8), once + 511 * 100u);
    // a validation keeps its verdicts for itself alone: a second one compiles again
    EXPECT_EQ(JsonSchemaValidator::steps_of(n, long_name, false), JsonSchemaValidator::steps_of(n, long_name, false));
    EXPECT_TRUE(n8.valid(long_name));
    // a name at a regex's ceiling, 19 003 instructions from 15 bytes: 64
    // checks are one compile within the budget (16 steps a unit and
    // 65 536); compiled every check they passed it at the fourth
    const json ceiling = one_name("(?:a{1000}){19}");
    EXPECT_TRUE(n.valid(ceiling));
    EXPECT_TRUE(n.validate(ceiling).empty());
    // a name that is no pattern fails every check, its verdict kept: one
    // violation a reference, each at the name and under its own path
    const json_schema three = json_schema::compile(name_fan_schema(3, 1), asserted).value();
    const json broken = one_name("(");
    EXPECT_FALSE(three.valid(broken));
    for (int round = 0; round < 2; ++round) {
        const auto v = three.validate(broken);
        ASSERT_EQ(v.size(), 3u);
        for (size_t i = 0; i < v.size(); ++i) {
            EXPECT_EQ(v[i].message.as_string_view(), "a string that is no regex");
            EXPECT_EQ(v[i].instance_location.as_string_view(), "/(");
            EXPECT_EQ(v[i].keyword_location.as_string_view(),
                      "/$ref/allOf/" + std::to_string(i) + "/$ref/propertyNames/format");
        }
    }
    // names of other members are each their own: one good, one not
    const auto w = three.validate(j(R"({"a+": 1, "[": 2})"));
    ASSERT_EQ(w.size(), 3u);
    for (const auto& x : w) {
        EXPECT_EQ(x.instance_location.as_string_view(), "/[");
    }
}

// format "regex" compiles a string it checks into a txt::regex and lets it
// go (DESIGN 1378): the regex's program is managed memory, which the
// collector's trigger counts, so validations of strings that spell out
// large programs make cycles due as any garbage does. The unit is one
// validation of the reviewer's 67-byte document (package 1376's review, L1;
// the seed regress-format-regex-large-programs of json_schema's harness),
// two strings of 18 bytes that each spell out 19 003 instructions, with
// no collection between; the plain memory the loop allocates on this
// thread and does not free (the peak) is bounded per validation by the
// engine's page heads, 4 096 B, as for a regex let go of
// (Regex_Tests.ARegexLetGoOfKeepsNoPlainMemory). Allocated: two compiles'
// working programs, their first-bytes walks and trees, 2 x 330 000, and the
// validator's records, a few KB: 680 000. The budget of a validation stops
// a third such compile (16 steps a unit of the 67 bytes and 65 536, against
// 19 003 units a program), which is why the unit is a document and not a
// string. At 722e5efc8 each compile's program stayed plain until the sweep:
// the peak grew by 608 KB a validation, and this test fails there (the
// figures in the progress file)
TEST(JsonSchema_Tests, AFormatRegexLetsGoOfNoPlainMemory) {
    json_schema::options asserted;
    asserted.format_assertion = true;
    const json_schema items = json_schema::compile(j(R"({"items":{"format":"regex"}})"), asserted).value();
    const json document = j(R"(["(?:a{1000}){19}","(?:a{1000}){19}"])");
    ASSERT_TRUE(items.valid(document));
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; },
                         [&](size_t n) {
                             size_t valid = 0;
                             for (size_t i = 0; i < n; ++i) {
                                 valid += items.valid(document) ? 1 : 0;
                             }
                             return valid;
                         },
                         memory_linearity::Options{.n = 16, .peak_per_unit = 4096, .allocated_per_unit = 680000,
                                                   .which = memory_linearity::memory::unmanaged,
                                                   .resolution = size_t(256) << 10});
}

namespace {
    // {"<keyword>": {"<p>0": true, ..., "<p>{n-1}": true}}
    std::string members_of(std::string_view keyword, std::string_view p, size_t n) {
        std::string t = "{\"" + std::string(keyword) + "\":{";
        for (size_t i = 0; i < n; ++i) {
            t += (i ? ",\"" : "\"") + std::string(p) + std::to_string(i) + "\":true";
        }
        return t + "}}";
    }

    // k {"$ref": "b"} under the root's allOf; b a resource of n
    // $dynamicAnchors, one $dynamicRef in the schema (never entered)
    json dynamic_scope_schema(size_t k, size_t n) {
        std::string t = R"({"$id":"https://x/a","allOf":[)";
        for (size_t i = 0; i < k; ++i) {
            t += i ? R"(,{"$ref":"b"})" : R"({"$ref":"b"})";
        }
        t += R"(],"$defs":{"r":{"$dynamicRef":"b#n0"},"b":{"$id":"https://x/b","$defs":{)";
        for (size_t i = 0; i < n; ++i) {
            t += (i ? ",\"d" : "\"d") + std::to_string(i) + R"(":{"$dynamicAnchor":"n)" + std::to_string(i) + "\"}";
        }
        return json::parse(sgcl::string(t + "}}}}")).value();
    }
}

// patternProperties charges its patterns where it is entered, 1 + patterns/16
// (DESIGN 955, fix round 4), as properties does, and resolves each key's
// regex at compile: k references to P patterns against {} take
// 1 + 2k + k(1 + P/16) steps, P against 4P four times the keyword's. The
// fan of 4000 over 16 000 patterns (4 million steps) stops at its budget
// (about 2.6 million); on f722d5e86 the fans of 10 took 21 steps
// whatever P and the fan of 4000 ran its 64 million lookups of the
// patterns' regexes to its end, valid
TEST(JsonSchema_Tests, APatternPropertiesFanStopsAtItsWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const json empty = j("{}");
    const json_schema fan = json_schema::compile(ref_fan_schema(10, members_of("patternProperties", "a", 1600))).value();
    const json_schema fan4 = json_schema::compile(ref_fan_schema(10, members_of("patternProperties", "a", 6400))).value();
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, empty, false), 1 + 2 * 10 + 10 * (1 + 100u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan4, empty, false), 1 + 2 * 10 + 10 * (1 + 400u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, empty, true), 1 + 2 * 10 + 10 * (1 + 100u));
    // a member still meets the patterns, each regex resolved at compile
    const json_schema matched = json_schema::compile(j(R"({"patternProperties": {"^x": {"type": "string"}, "y$": false}})")).value();
    EXPECT_TRUE(matched.valid(j(R"({"x1": "a", "z": 1})")));
    EXPECT_FALSE(matched.valid(j(R"({"x1": 1})")));
    const auto m = matched.validate(j(R"({"x1": 1, "ay": 2})"));
    ASSERT_EQ(m.size(), 2u);
    EXPECT_EQ(m[0].keyword_location.as_string_view(), "/patternProperties/^x/type");
    EXPECT_EQ(m[1].keyword_location.as_string_view(), "/patternProperties/y$");
    const json_schema wide = json_schema::compile(ref_fan_schema(4000, members_of("patternProperties", "a", 16000))).value();
    ASSERT_GT(1 + 2 * 4000 + 4000 * (1 + 1000u), wide.work_budget(empty));   // the steps by the formula above
    EXPECT_FALSE(wide.valid(empty));
    const auto v = wide.validate(empty);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(stopped_by_budget(v));
    EXPECT_TRUE(v[0].keyword_location.as_string_view().ends_with("/$ref/patternProperties")) << v[0].keyword_location.as_string_view();
}

// dependentSchemas charges its keys where it is entered, 1 + keys/16 (a
// lookup each in the value; DESIGN 955, fix round 4): k references to D
// keys take 1 + 2k + k(1 + D/16) steps against {} and one more an entry
// for a key the value holds (its schema entered). The fan of 4000 over
// 16 000 keys (4 million steps) stops at its budget (about 2.6 million);
// on f722d5e86 the fans of 10 took 21 steps whatever D (31 holding a key)
// and the fan of 4000 ran its 64 million lookups to its end, valid
TEST(JsonSchema_Tests, ADependentSchemasFanStopsAtItsWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const json empty = j("{}");
    const json one = j(R"({"k7": 1})");
    const json_schema fan = json_schema::compile(ref_fan_schema(10, members_of("dependentSchemas", "k", 1600))).value();
    const json_schema fan4 = json_schema::compile(ref_fan_schema(10, members_of("dependentSchemas", "k", 6400))).value();
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, empty, false), 1 + 2 * 10 + 10 * (1 + 100u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan4, empty, false), 1 + 2 * 10 + 10 * (1 + 400u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, one, false), 1 + 2 * 10 + 10 * (2 + 100u));
    EXPECT_TRUE(fan.valid(one));
    // a key the value holds still applies its schema
    const json_schema dep = json_schema::compile(j(R"({"dependentSchemas": {"a": {"required": ["b"]}, "c": false}})")).value();
    EXPECT_TRUE(dep.valid(j(R"({"a": 1, "b": 2})")));
    EXPECT_TRUE(dep.valid(j("{}")));
    const auto d = dep.validate(j(R"({"a": 1, "c": 2})"));
    ASSERT_EQ(d.size(), 2u);
    EXPECT_EQ(d[0].keyword_location.as_string_view(), "/dependentSchemas/a/required");
    EXPECT_EQ(d[1].keyword_location.as_string_view(), "/dependentSchemas/c");
    const json_schema wide = json_schema::compile(ref_fan_schema(4000, members_of("dependentSchemas", "k", 16000))).value();
    ASSERT_GT(1 + 2 * 4000 + 4000 * (1 + 1000u), wide.work_budget(empty));   // the steps by the formula above
    EXPECT_FALSE(wide.valid(empty));
    const auto v = wide.validate(empty);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(stopped_by_budget(v));
    EXPECT_TRUE(v[0].keyword_location.as_string_view().ends_with("/$ref/dependentSchemas")) << v[0].keyword_location.as_string_view();
}

// Entering a resource charges its $dynamicAnchor names, a step every 16
// (DESIGN 955, fix round 4): each one is looked up in the dynamic scope's
// index (by the name's id, no allocation) and cleared at the leave. k
// references to a resource of n names take 1 + k(2 + n/16) steps (the
// root, each reference and its target entered), n against 4n four times
// the names'. The fan of 16 000 over 16 000 names (16 million steps) stops
// at its budget (about 8.7 million); on f722d5e86 the fans of 10 took 21
// steps whatever n and the fan of 16 000 ran its 256 million entries and
// erases of the names to its end, valid
TEST(JsonSchema_Tests, ADynamicScopeFanStopsAtItsWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const json empty = j("{}");
    const json_schema fan = json_schema::compile(dynamic_scope_schema(10, 1600)).value();
    const json_schema fan4 = json_schema::compile(dynamic_scope_schema(10, 6400)).value();
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, empty, false), 1 + 10 * (2 + 100u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan4, empty, false), 1 + 10 * (2 + 400u));
    EXPECT_EQ(JsonSchemaValidator::steps_of(fan, empty, true), 1 + 10 * (2 + 100u));
    EXPECT_TRUE(fan.valid(empty));
    const json_schema wide = json_schema::compile(dynamic_scope_schema(16000, 16000)).value();
    ASSERT_GT(1 + 16000 * (2 + 1000u), wide.work_budget(empty));   // the steps by the formula above
    EXPECT_FALSE(wide.valid(empty));
    const auto v = wide.validate(empty);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_TRUE(stopped_by_budget(v));
}

// options::work_budget at its boundaries: 0 is the bound derived (by hand
// for {"type": "string"} and "abc": the schema's units 12, its object, the
// member, the key's 4 bytes and the string's 6; the instance's 4, the
// value and its 3 bytes: 16 x 16 + 65 536 = 65 792); the derived value
// given acts as 0; a raised one lets the fan-out of 1600 run to its end;
// 1 lets a schema of one object through and stops one of two at the
// second, its violation where it stopped
TEST(JsonSchema_Tests, AWorkBudgetOptionAtItsBoundaries) {
    const json null_value;
    const json abc = j(R"("abc")");
    json_schema::options o;
    EXPECT_EQ(o.work_budget, 0u);
    const json_schema str = json_schema::compile(j(R"({"type": "string"})"), o).value();
    EXPECT_EQ(str.work_budget(abc), 65792u);
    // the derived value given: the same stop as the default's
    const json_schema large = json_schema::compile(fan_out_schema(1600)).value();
    o.work_budget = large.work_budget(null_value);
    const json_schema same = json_schema::compile(fan_out_schema(1600), o).value();
    EXPECT_EQ(same.work_budget(null_value), o.work_budget);
    const auto v = same.validate(null_value);
    ASSERT_TRUE(stopped_by_budget(v));
    EXPECT_EQ(v.back().message.as_string_view(), "the validation stopped: " + std::to_string(o.work_budget + 1) + " steps against a work budget of " +
                                                     std::to_string(o.work_budget) + " (options::work_budget)");
    EXPECT_FALSE(same.valid(null_value));
    // raised: to its end
    o.work_budget = 6000000;
    const json_schema raised = json_schema::compile(fan_out_schema(1600), o).value();
    EXPECT_EQ(raised.work_budget(null_value), 6000000u);
    EXPECT_TRUE(raised.valid(null_value));
    EXPECT_TRUE(raised.validate(null_value).empty());
    // 1: one schema object, then the second stops
    o.work_budget = 1;
    const json_schema one = json_schema::compile(j(R"({"type": "string"})"), o).value();
    EXPECT_TRUE(one.valid(abc));
    EXPECT_TRUE(one.validate(abc).empty());
    const json_schema two = json_schema::compile(j(R"({"properties": {"a": {"type": "string"}}})"), o).value();
    const json a = j(R"({"a": "x"})");
    EXPECT_FALSE(two.valid(a));
    const auto w = two.validate(a);
    ASSERT_EQ(w.size(), 1u);
    EXPECT_EQ(w[0].code, errc::limit_exceeded);
    // the root's step, then properties' look at the member, a step: past 1
    // there, before the member's subschema
    EXPECT_EQ(w[0].instance_location.as_string_view(), "");
    EXPECT_EQ(w[0].keyword_location.as_string_view(), "/properties");
    EXPECT_EQ(w[0].message.as_string_view(), "the validation stopped: 2 steps against a work budget of 1 (options::work_budget)");
    // the codes of the other violations
    const auto f = json_schema::compile(j(R"({"type": "integer"})")).value().validate(abc);
    ASSERT_EQ(f.size(), 1u);
    EXPECT_EQ(f[0].code, errc::invalid_value);
    const auto c = json_schema::compile(all_of_schema(1, R"({"$ref":"#"})")).value().validate(null_value);
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].code, errc::depth_limit);
}

namespace {
    // The anyOf shape of DESIGN 955 (280 KB): items' anyOf of 5000
    // {"type": "null"}, against 50 000 strings. Every item fails each
    // branch and the anyOf, which keeps its branches' violations: 5001 an
    // item, 250 million in all; 9.67 million were collected before the work
    // budget stopped e61878d61, 6.7 GB of maxrss
    json any_of_items_schema(size_t k) {
        std::string t = R"({"items":{"anyOf":[)";
        for (size_t i = 0; i < k; ++i) {
            t += i ? R"(,{"type":"null"})" : R"({"type":"null"})";
        }
        t += "]}}";
        return json::parse(sgcl::string(t)).value();
    }

    json strings(size_t n) {
        std::string t = "[";
        for (size_t i = 0; i < n; ++i) {
            t += i ? R"(,"a")" : R"("a")";
        }
        t += "]";
        return json::parse(sgcl::string(t)).value();
    }

    // the stop of max_violations m at the n-th violation that no
    // applicator can drop any more
    std::string max_violations_stop(size_t n, size_t m) {
        return "the validation stopped: " + std::to_string(n) + " violations against max_violations " + std::to_string(m);
    }
}

// validate() keeps options::max_violations violations at most (100 by
// default, DESIGN 955); past them under an open anyOf (oneOf, not, if,
// contains), whose failing subschemas' violations go if it holds, they
// are counted, not kept, and the one that no applicator can drop any more
// stops the validation, its last violation a limit_exceeded naming the
// count and the option. The anyOf shape: the first item's 5000 branches
// fail (100 kept, 4900 counted), then the anyOf itself, the 5001st, which
// stops it at /0, /items/anyOf: 101 violations. Its validation's peak,
// measured (the final code, Debug): 49 840 B; on e61878d61 the shape kept
// every violation (6.7 GB of maxrss)
TEST(JsonSchema_Tests, ValidateStopsAtMaxViolations) {
    const json_schema s = json_schema::compile(any_of_items_schema(5000)).value();
    const json instance = strings(50000);
    EXPECT_FALSE(s.valid(instance));
    const auto v = s.validate(instance);
    ASSERT_EQ(v.size(), 101u);
    for (size_t i = 0; i < 100; ++i) {
        EXPECT_EQ(v[i].code, errc::invalid_value) << i;
    }
    EXPECT_EQ(v[0].keyword_location.as_string_view(), "/items/anyOf/0/type");
    EXPECT_EQ(v[99].keyword_location.as_string_view(), "/items/anyOf/99/type");
    EXPECT_EQ(v[100].code, errc::limit_exceeded);
    EXPECT_EQ(v[100].message.as_string_view(), max_violations_stop(5001, 100));
    EXPECT_EQ(v[100].instance_location.as_string_view(), "/0");
    EXPECT_EQ(v[100].keyword_location.as_string_view(), "/items/anyOf");
    EXPECT_FALSE(stopped_by_budget(v));
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    memory_meter m;
    const size_t n = s.validate(instance).size();
    m.stop();
    EXPECT_EQ(n, 101u);
    RecordProperty("peak_bytes", std::to_string(m.peak_bytes()));
    std::printf("the anyOf shape's validation: peak %zu B\n", m.peak_bytes());
    EXPECT_LT(m.peak_bytes(), size_t(1) << 20);
}

// The default max_violations without naming the option (DESIGN 955): 3
// items of 500 failing branches gather 1503 violations; the first item's
// 500 and its anyOf's (the 501st, which no applicator can drop) stop it
// with 100 kept; written with what e61878d61 has too, where all 1503 were
// returned
TEST(JsonSchema_Tests, ValidateKeepsAHundredViolationsByDefault) {
    std::string t = R"({"items":{"anyOf":[)";
    for (size_t i = 0; i < 500; ++i) {
        t += i ? R"(,{"type":"null"})" : R"({"type":"null"})";
    }
    t += "]}}";
    const json_schema s = json_schema::compile(json::parse(sgcl::string(t)).value()).value();
    const auto v = s.validate(j(R"(["a", "a", "a"])"));
    ASSERT_EQ(v.size(), 101u);
    EXPECT_EQ(v.back().code, errc::limit_exceeded);
    EXPECT_EQ(v.back().message.substr(0, 24), "the validation stopped: ");
}

// options::max_violations at its boundaries (each a value of 3 items of
// 500 failing branches, 501 violations an item): 1 keeps the first
// violation, the anyOf's 501st stops it; 0 acts as 1; the default 100; a
// raised value (200: 200 kept); 1502, the 1503rd stops; a value at or
// above the 1503 a validation gathers: all of them, no stop; valid() the
// same in each
TEST(JsonSchema_Tests, AMaxViolationsOptionAtItsBoundaries) {
    json_schema::options o;
    EXPECT_EQ(o.max_violations, 100u);
    const json instance = strings(3);
    const json schema = any_of_items_schema(500);
    for (size_t m : {size_t(1), size_t(0), size_t(100), size_t(200)}) {
        o.max_violations = m;
        const size_t cap = m ? m : 1;
        const json_schema s = json_schema::compile(schema, o).value();
        EXPECT_FALSE(s.valid(instance));
        const auto v = s.validate(instance);
        ASSERT_EQ(v.size(), cap + 1) << m;
        EXPECT_EQ(v[0].code, errc::invalid_value);
        EXPECT_EQ(v[0].keyword_location.as_string_view(), "/items/anyOf/0/type");
        EXPECT_EQ(v[cap - 1].keyword_location.as_string_view(), "/items/anyOf/" + std::to_string(cap - 1) + "/type");
        EXPECT_EQ(v.back().code, errc::limit_exceeded);
        EXPECT_EQ(v.back().message.as_string_view(), max_violations_stop(501, cap));
        EXPECT_EQ(v.back().instance_location.as_string_view(), "/0");
        EXPECT_EQ(v.back().keyword_location.as_string_view(), "/items/anyOf");
    }
    for (size_t m : {size_t(1503), size_t(1504), SIZE_MAX}) {
        o.max_violations = m;
        const json_schema s = json_schema::compile(schema, o).value();
        EXPECT_FALSE(s.valid(instance));
        const auto v = s.validate(instance);
        ASSERT_EQ(v.size(), 1503u) << m;
        EXPECT_EQ(v.back().code, errc::invalid_value);
        EXPECT_EQ(v.back().keyword_location.as_string_view(), "/items/anyOf");
        EXPECT_EQ(v.back().instance_location.as_string_view(), "/2");
    }
    // one short: the third anyOf's own, the 1503rd, stops
    o.max_violations = 1502;
    const auto v = json_schema::compile(schema, o).value().validate(instance);
    ASSERT_EQ(v.size(), 1503u);
    EXPECT_EQ(v.back().message.as_string_view(), max_violations_stop(1503, 1502));
    EXPECT_EQ(v.back().instance_location.as_string_view(), "/2");
    // a valid instance: nothing, whatever the cap
    o.max_violations = 1;
    const json_schema one = json_schema::compile(j(R"({"type": "string"})"), o).value();
    EXPECT_TRUE(one.valid(j(R"("abc")")));
    EXPECT_TRUE(one.validate(j(R"("abc")")).empty());
    // exactly one violation under a cap of 1: no stop
    const auto w = one.validate(j("1"));
    ASSERT_EQ(w.size(), 1u);
    EXPECT_EQ(w[0].code, errc::invalid_value);
}

namespace {
    // the reviewer's shapes of DESIGN 955 D2: a valid value whose
    // applicator drops more than max_violations failures below it
    json contains_late() {   // {"contains": {"const": "x"}}, "x" at 150 of 200
        std::string t = "[";
        for (size_t i = 0; i < 200; ++i) {
            t += std::string(i ? "," : "") + (i == 150 ? "\"x\"" : "\"y\"");
        }
        return json::parse(sgcl::string(t + "]")).value();
    }
}

// What the cap counts (DESIGN 955, fix round 3): only the violations no
// applicator can drop any more. Under an open anyOf, oneOf, not, if or
// contains past the cap, a failure is counted, not kept, and the count
// goes with the applicator's drop: a valid value gives no violation
// whatever the cap. Each failed on 79748dd73 (validate() the stop alone,
// or 100 branch failures and the stop, valid() true)
TEST(JsonSchema_Tests, ValidateGivesNothingForAValidValueWhateverTheCap) {
    // contains: 150 failing items before the one that matches
    const json_schema contains = json_schema::compile(j(R"({"contains": {"const": "x"}})")).value();
    EXPECT_TRUE(contains.valid(contains_late()));
    EXPECT_TRUE(contains.validate(contains_late()).empty());
    // not: 150 failing items under it
    const json numbers = [] {
        std::string t = "[";
        for (size_t i = 0; i < 150; ++i) {
            t += (i ? "," : "") + std::to_string(i);
        }
        return json::parse(sgcl::string(t + "]")).value();
    }();
    const json_schema not_strings = json_schema::compile(j(R"({"not": {"items": {"type": "string"}}})")).value();
    EXPECT_TRUE(not_strings.valid(numbers));
    EXPECT_TRUE(not_strings.validate(numbers).empty());
    // oneOf: a discriminated union of 150 branches, the last the value's
    std::string u = R"({"oneOf":[)";
    for (size_t i = 0; i < 150; ++i) {
        u += std::string(i ? "," : "") + R"({"properties":{"kind":{"const":"k)" + std::to_string(i) + R"("}}})";
    }
    const json_schema one_of = json_schema::compile(json::parse(sgcl::string(u + "]}")).value()).value();
    EXPECT_TRUE(one_of.valid(j(R"({"kind": "k149"})")));
    EXPECT_TRUE(one_of.validate(j(R"({"kind": "k149"})")).empty());
    // anyOf: 150 failing branches before the one that matches
    std::string t = R"({"anyOf":[)";
    for (size_t i = 0; i < 150; ++i) {
        t += R"({"type":"null"},)";
    }
    const json_schema any_of = json_schema::compile(json::parse(sgcl::string(t + R"({"type":"string"}]})")).value()).value();
    EXPECT_TRUE(any_of.valid(j(R"("a")")));
    EXPECT_TRUE(any_of.validate(j(R"("a")")).empty());
    // if: its failures are never the value's
    std::string i = R"({"if": {"allOf": [)";
    for (size_t k = 0; k < 150; ++k) {
        i += std::string(k ? "," : "") + R"({"type":"null"})";
    }
    const json_schema if_ = json_schema::compile(json::parse(sgcl::string(i + R"(]}, "else": {"type": "string"}})")).value()).value();
    EXPECT_TRUE(if_.valid(j(R"("a")")));
    EXPECT_TRUE(if_.validate(j(R"("a")")).empty());
    // a cap of 1 changes none of it
    json_schema::options o;
    o.max_violations = 1;
    EXPECT_TRUE(json_schema::compile(j(R"({"contains": {"const": "x"}})"), o).value().validate(contains_late()).empty());
    EXPECT_TRUE(json_schema::compile(json::parse(sgcl::string(u + "]}")).value(), o).value().validate(j(R"({"kind": "k149"})")).empty());
    // and a value that fails them still gives its violations: the
    // contains of no "x", 200 failures dropped, its own kept
    const auto v = contains.validate(strings(200));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].keyword_location.as_string_view(), "/contains");
    EXPECT_EQ(v[0].code, errc::invalid_value);
}

// The violations an open anyOf holds stay at the cap however many of its
// branches fail (DESIGN 955): k failing branches and a matching one, the
// value valid; the validation's peak at k = 500 and at 4k = 2000 the same
// within 16 KB (Debug, measured: 59 216 and 59 216 B); the control
// without a cap keeps every failure until the drop: 311 632 and
// 1 197 136 B, about 590 B a failure
TEST(JsonSchema_Tests, TheViolationsHeldUnderAnOpenAnyOfStayAtTheCap) {
    auto schema = [](size_t k, size_t cap = 100) {
        std::string t = R"({"items":{"anyOf":[)";
        for (size_t i = 0; i < k; ++i) {
            t += R"({"type":"null"},)";
        }
        json_schema::options o;
        o.max_violations = cap;
        return json_schema::compile(json::parse(sgcl::string(t + R"({"type":"string"}]}})")).value(), o).value();
    };
    const json instance = strings(10);
    const json_schema small = schema(500);
    const json_schema large = schema(2000);
    EXPECT_TRUE(small.validate(instance).empty());
    EXPECT_TRUE(large.validate(instance).empty());
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug";
    }
    auto peak = [&](const json_schema& s) {
        memory_meter m;
        const size_t n = s.validate(instance).size();
        m.stop();
        EXPECT_EQ(n, 0u);
        return m.peak_bytes();
    };
    const size_t p_small = peak(small);
    const size_t p_large = peak(large);
    std::printf("held under an open anyOf: peak %zu B at 500 branches, %zu B at 2000\n", p_small, p_large);
    EXPECT_LT(p_large, p_small + 16384);
    // the control: no cap, every failure kept until the drop
    const size_t c_small = peak(schema(500, SIZE_MAX));
    const size_t c_large = peak(schema(2000, SIZE_MAX));
    std::printf("kept under an open anyOf (no cap): peak %zu B at 500 branches, %zu B at 2000\n", c_small, c_large);
    EXPECT_GT(c_large, c_small + 16384);
}

// The fuzz seeds under the default budget, as the harness runs them
// (max_depth 12, format_assertion by the first byte): none stops but the
// fan-outs made to: two of 240 and 260 KB of {"$ref": ""} and {"$ref": "#"}
// in the root's allOf, about 400 000 000 schema objects against budgets
// of 7.7 and 9.0 million (valid() stops at the budget, validate() at
// max_violations first), three of w^d checks of a property name's
// "format": "regex" (16^4, 32^3, 8^5 against budgets of about 100 000:
// DESIGN 1378's ref-fan-out-of-property-names-*, which compiled the name at
// every check before), and three budget-stop-* seeds of "format": "regex"
// strings whose programs the budget pays for until it stops them (programs
// just past a size class's or a page's edge, json_schema's fuzz row:
// DESIGN 1378, fix round 1); of the others the most work against its budget
// is printed (RecordProperty most_of_budget: of validate()'s walk, or of
// valid()'s where validate() stops at max_violations), and how many seeds
// validate() stops at max_violations (stopped_by_max_violations)
TEST(JsonSchema_Tests, TheFuzzSeedsPassTheDefaultWorkBudget) {
    using sgcl::encoding::detail::JsonSchemaValidator;
    const auto dir = source_root() / "tests/encoding/fuzz/seeds/json_schema";
    size_t seen = 0, stopped = 0, capped = 0;
    double most = 0;
    std::string most_name;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        std::ifstream in(entry.path(), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string t = ss.str();
        if (t.empty()) {
            continue;
        }
        const std::string body = t.substr(1);
        const size_t zero = body.find('\0');
        auto schema = json::parse(sgcl::string(zero == std::string::npos ? body : body.substr(0, zero)));
        auto instance = json::parse(sgcl::string(zero == std::string::npos ? std::string("null") : body.substr(zero + 1)));
        if (!schema || !instance) {
            continue;
        }
        json_schema::options o;
        o.format_assertion = t[0] & 1;
        o.max_depth = 12;
        auto s = json_schema::compile(*schema, o);
        if (!s) {
            continue;
        }
        ++seen;
        const std::string name = entry.path().filename().string();
        const bool fan_out = name.rfind("ref-fan-out-", 0) == 0 || name.rfind("budget-stop-", 0) == 0;
        const auto v = s->validate(*instance);
        const bool capped_here = !v.empty() && v.back().code == errc::limit_exceeded && !stopped_by_budget(v);
        capped += capped_here;
        if (!fan_out) {
            EXPECT_FALSE(stopped_by_budget(v)) << name;
        } else {
            // validate() stops at the budget or at the cap (each $ref to
            // the root a violation of its own), valid() at the budget
            EXPECT_TRUE(!v.empty() && v.back().code == errc::limit_exceeded) << name;
            EXPECT_FALSE(s->valid(*instance)) << name;
        }
        if (fan_out) {
            ++stopped;
            continue;
        }
        // a seed whose validate() max_violations stops: valid()'s walk
        // (the anyOf seed's whole collecting walk 250 million objects,
        // never run: validate() stops at its 101st violation)
        const double share = double(JsonSchemaValidator::steps_of(*s, *instance, !capped_here)) / double(s->work_budget(*instance));
        if (share > most) {
            most = share;
            most_name = name;
        }
    }
    EXPECT_EQ(stopped, 8u);
    EXPECT_GT(seen, 100u);
    RecordProperty("most_of_budget", std::to_string(most) + " " + most_name);
    RecordProperty("stopped_by_max_violations", std::to_string(capped));
    EXPECT_LT(most, 1.0) << most_name;
}

// A fan-out past the work budget is no valid value (DESIGN 955): the
// fan-out of 1600 x 1600 would enter 5 123 201 schema objects against a
// default budget of about 834 000 (16 a unit; 3 139 072 at 64) and stops, valid()
// false and validate()'s last violation the stop's; written with what
// eeeb2bc11 has too, where it ran to its end and was valid
TEST(JsonSchema_Tests, AFanOutPastItsWorkBudgetIsNotValid) {
    const json null_value;
    std::string t = R"({"allOf":[)";
    for (size_t i = 0; i < 1600; ++i) {
        t += i ? R"(,{"$ref":"#/$defs/a"})" : R"({"$ref":"#/$defs/a"})";
    }
    t += R"(],"$defs":{"a":{"allOf":[)";
    for (size_t i = 0; i < 1600; ++i) {
        t += i ? R"(,{"$ref":"#/$defs/b"})" : R"({"$ref":"#/$defs/b"})";
    }
    t += R"(]},"b":true}})";
    const json_schema s = json_schema::compile(json::parse(sgcl::string(t)).value()).value();
    EXPECT_FALSE(s.valid(null_value));
    const auto v = s.validate(null_value);
    ASSERT_FALSE(v.empty());
    EXPECT_EQ(v.back().message.as_string_view().substr(0, 24), "the validation stopped: ");
}
