//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Avro (Apache Avro 1.12 specification): the spec's own examples of the
// binary encoding worked out by hand, and fastavro (the scratch venv's,
// run as a program: tests/encoding/oracle/avro_oracle.py) as the oracle of
// the canonical form, the fingerprint, the binary encoding of every type,
// the JSON encoding and schema resolution; typed values through a type's
// view; the decoder's limits and refusals.
#include <sgcl/encoding/avro.h>
#include <sgcl/io.h>
#include <sgcl/time.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/common/small_stack.h>
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>
#include <tests/source_root.h>
#include <tests/types.h>
#include <src/core/detail/stack_guard.h>   // the library's own header: the stack left

#include <array>
#include <atomic>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <type_traits>
#include <vector>
#include <cstdio>
#include <fstream>
#include <sstream>

using namespace sgcl::encoding;

namespace {
    namespace fs = std::filesystem;

    std::string python() {
        const char* home = std::getenv("HOME");
        std::string p = home ? std::string(home) + "/Programming/oracles/venv-g14/bin/python3" : std::string();
        return !p.empty() && fs::exists(p) ? p : std::string();
    }

#define SKIP_WITHOUT_FASTAVRO()                                                       \
    if (python().empty())                                                             \
    GTEST_SKIP() << "no ~/Programming/oracles/venv-g14 (fastavro)"

    std::string run(const std::string& args) {
        std::string c = "'" + python() + "' -I '" + std::string(source_root_text()) + "/tests/encoding/oracle/avro_oracle.py' " + args + " 2>&1";
        std::string out;
        if (FILE* f = ::popen(c.c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
                out.append(buf, n);
            }
            ::pclose(f);
        }
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    }

    std::string put(const fs::path& p, const std::string& text) {
        std::ofstream(p, std::ios::binary) << text;
        return "'" + p.string() + "'";
    }

    std::string to_hex(const sgcl::vector<std::byte>& b) {
        std::string s;
        char buf[3];
        for (auto x : b) {
            std::snprintf(buf, sizeof(buf), "%02x", unsigned(x));
            s += buf;
        }
        return s;
    }

    sgcl::vector<std::byte> unhex(std::string_view h) {
        sgcl::vector<std::byte> v;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            v.push_back(std::byte(std::stoi(std::string(h.substr(i, 2)), nullptr, 16)));
        }
        return v;
    }

    avro_schema schema(const char* text) {
        auto s = avro_schema::parse(sgcl::string(text));
        EXPECT_TRUE(s) << text << ": " << s.error().message();
        return value_of(s);   // a schema that does not parse ends the test, never an empty schema returned
    }

    sgcl::vector<std::byte> encoded(const char* schema_text, const char* datum) {
        auto s = schema(schema_text);
        auto e = avro::encode_json(json::parse(sgcl::string(datum)).value(), s);
        EXPECT_TRUE(e) << datum << ": " << e.error().message();
        return e ? *e : sgcl::vector<std::byte>();
    }

    struct Case {
        const char* schema;
        const char* datum;   // in the JSON encoding
    };

    const Case Cases[] = {
        {R"({"type":"record","name":"All","namespace":"org.example","fields":[
            {"name":"n","type":"null"},{"name":"b","type":"boolean"},{"name":"i","type":"int"},{"name":"l","type":"long"},
            {"name":"f","type":"float"},{"name":"d","type":"double"},{"name":"y","type":"bytes"},{"name":"s","type":"string"}]})",
         R"({"n":null,"b":true,"i":-2147483648,"l":9223372036854775807,"f":1.5,"d":-0.1,"y":"\u0000ÿ\u0080a","s":"zażółć 😀"})"},
        {R"({"type":"record","name":"Mixed","fields":[
            {"name":"color","type":{"type":"enum","name":"Color","symbols":["RED","GREEN","BLUE"]}},
            {"name":"id","type":{"type":"fixed","name":"Id","size":4}},
            {"name":"tags","type":{"type":"array","items":"string"}},
            {"name":"scores","type":{"type":"map","values":["null","double"]}},
            {"name":"inner","type":{"type":"record","name":"Inner","fields":[{"name":"x","type":"int"},{"name":"c","type":"Color"}]}},
            {"name":"choice","type":["null","string","long","Inner"]},
            {"name":"empty","type":{"type":"array","items":"long"}}]})",
         R"({"color":"BLUE","id":"\u0001\u0002\u0003þ","tags":["a","","long text"],"scores":{"x":{"double":2.5},"y":null},
            "inner":{"x":-1,"c":"GREEN"},"choice":{"Inner":{"x":7,"c":"RED"}},"empty":[]})"},
        {R"({"type":"record","name":"Logical","fields":[
            {"name":"amount","type":{"type":"bytes","logicalType":"decimal","precision":10,"scale":2}},
            {"name":"uid","type":{"type":"string","logicalType":"uuid"}},
            {"name":"day","type":{"type":"int","logicalType":"date"}},
            {"name":"at","type":{"type":"long","logicalType":"timestamp-millis"}},
            {"name":"us","type":{"type":"long","logicalType":"timestamp-micros"}},
            {"name":"t","type":{"type":"int","logicalType":"time-millis"}}]})",
         R"({"amount":"\u0004Ò","uid":"6ba7b810-9dad-11d1-80b4-00c04fd430c8","day":19723,"at":1704067200123,"us":-1,"t":43200000})"},
        {R"({"type":"record","name":"Node","fields":[{"name":"v","type":"int"},{"name":"next","type":["null","Node"]}]})",
         R"({"v":1,"next":{"Node":{"v":2,"next":{"Node":{"v":3,"next":null}}}}})"},
        {R"(["null","string"])", R"({"string":"a"})"},
        {R"({"type":"array","items":{"type":"map","values":"long"}})", R"([{"a":1},{},{"b":-64,"c":64}])"},
    };
}

// The spec's "Binary Encoding": zig-zag varints (0 is 00, -1 01, 1 02, -2
// 03, 2 04, -64 7f, 64 80 01), the record example {"a": 27, "b": "foo"} as
// 36 06 66 6f 6f, the array [3, 27] of longs as 04 06 36 00, a union
// ["null","string"]'s null as 00 and "a" as 02 02 61
TEST(Avro, TheSpecsExamples) {
    const char* longs = R"("long")";
    const std::pair<const char*, const char*> zigzag[] = {{"0", "00"}, {"-1", "01"}, {"1", "02"}, {"-2", "03"}, {"2", "04"}, {"-64", "7f"}, {"64", "8001"}};
    for (auto [v, h] : zigzag) {
        EXPECT_EQ(to_hex(encoded(longs, v)), h) << v;
    }
    const char* record = R"({"type":"record","name":"test","fields":[{"name":"a","type":"long"},{"name":"b","type":"string"}]})";
    EXPECT_EQ(to_hex(encoded(record, R"({"a":27,"b":"foo"})")), "3606666f6f");
    EXPECT_EQ(to_hex(encoded(R"({"type":"array","items":"long"})", "[3,27]")), "04063600");
    EXPECT_EQ(to_hex(encoded(R"(["null","string"])", "null")), "00");
    EXPECT_EQ(to_hex(encoded(R"(["null","string"])", R"({"string":"a"})")), "020261");
    // and back, a block of a negative count with its size (the spec: -2 items, 2 bytes)
    auto arr = schema(R"({"type":"array","items":"long"})");
    auto back = avro::decode_json(unhex("0304063600"), arr);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(back->to_string(), "[3,27]");
    EXPECT_EQ(avro::to_json_text(unhex("3606666f6f"), schema(record)).value(), R"({"a":27,"b":"foo"})");
}

// "Parsing Canonical Form": [PRIMITIVES] {"type":"int"} as "int",
// [FULLNAMES] names in full, [STRIP] doc, aliases, defaults and logical
// types gone, [ORDER] name, type, fields, symbols, items, values, size,
// [WHITESPACE] none; a named type given again by its name
TEST(Avro, TheCanonicalForm) {
    auto t = schema(R"({"type":"record","namespace":"a.b","name":"R","doc":"d","aliases":["Q"],
        "fields":[{"name":"x","type":{"type":"int"},"default":1,"doc":"x"},
                  {"name":"f","type":{"size":2,"name":"F","type":"fixed"}},
                  {"name":"e","type":{"symbols":["A","B"],"type":"enum","name":"c.E"}},
                  {"name":"g","type":"F"},
                  {"name":"t","type":{"type":"long","logicalType":"timestamp-millis"}}]})");
    EXPECT_EQ(t.canonical(), R"({"name":"a.b.R","type":"record","fields":[{"name":"x","type":"int"},{"name":"f","type":{"name":"a.b.F","type":"fixed","size":2}},)"
                             R"({"name":"e","type":{"name":"c.E","type":"enum","symbols":["A","B"]}},{"name":"g","type":"a.b.F"},{"name":"t","type":"long"}]})");
    EXPECT_EQ(t.full_name(), "a.b.R");
    EXPECT_EQ(schema(R"("string")").canonical(), R"("string")");
    EXPECT_EQ(schema(R"({"type":"map","values":{"type":"array","items":"int"}})").canonical(), R"({"type":"map","values":{"type":"array","items":"int"}})");
    // the fingerprint of the canonical form: CRC-64-AVRO; "null" from fastavro below
}

TEST(Avro, CanonicalFormsAndFingerprintsAgainstFastavro) {
    SKIP_WITHOUT_FASTAVRO();
    sgcl_test::TempDir dir("avro");
    int i = 0;
    for (const auto& c : Cases) {
        auto path = put(dir.path() / ("s" + std::to_string(i++) + ".json"), c.schema);
        auto out = run("canonical " + path);
        auto nl = out.find('\n');
        ASSERT_NE(nl, std::string::npos) << out;
        auto s = schema(c.schema);
        EXPECT_EQ(std::string(s.canonical().as_string_view()), out.substr(0, nl));
        // fastavro gives the fingerprint's eight bytes, little-endian, as hex
        char buf[17];
        uint64_t f = s.fingerprint();
        for (int k = 0; k < 8; ++k) {
            std::snprintf(buf + 2 * k, 3, "%02x", unsigned((f >> (8 * k)) & 0xFF));
        }
        EXPECT_EQ(std::string(buf), out.substr(nl + 1)) << c.schema;
    }
}

// Every type both ways: our binary is fastavro's, fastavro's datum read is the datum
TEST(Avro, BinaryAndJsonEncodingsAgainstFastavro) {
    SKIP_WITHOUT_FASTAVRO();
    sgcl_test::TempDir dir("avro");
    int i = 0;
    for (const auto& c : Cases) {
        auto sp = put(dir.path() / ("s" + std::to_string(i) + ".json"), c.schema);
        auto dp = put(dir.path() / ("d" + std::to_string(i) + ".json"), std::string(json::parse(sgcl::string(c.datum)).value().to_string().as_string_view()));
        ++i;
        auto theirs = run("encode " + sp + " " + dp);
        auto ours = encoded(c.schema, c.datum);
        // fastavro's JSON reader fails on a recursive type's union (a label of its
        // own type it does not find): that case goes by fastavro's decoding of ours alone
        if (theirs.rfind("Traceback", 0) != 0) {
            EXPECT_EQ(to_hex(ours), theirs) << c.schema;
            auto back = avro::decode_json(unhex(theirs), schema(c.schema));
            ASSERT_TRUE(back) << back.error().message();
            EXPECT_EQ(back->to_string(), json::parse(sgcl::string(c.datum)).value().to_string());
        } else {
            EXPECT_NE(std::string(c.schema).find("Node"), std::string::npos) << theirs;
        }
        auto hp = put(dir.path() / ("h" + std::to_string(i) + ".hex"), to_hex(ours));
        EXPECT_EQ(run("again " + sp + " " + hp), to_hex(ours)) << c.schema;   // fastavro reads ours as the same datum
        auto decoded = run("decode " + sp + " " + hp);
        if (decoded.rfind("Traceback", 0) == 0 && std::string(c.schema).find("Node") != std::string::npos) {
            continue;   // its JSON writer fails on the recursive union alike
        }
        auto theirs_json = json::parse(sgcl::string(decoded));
        ASSERT_TRUE(theirs_json) << decoded;
        EXPECT_EQ(theirs_json->to_string(), json::parse(sgcl::string(c.datum)).value().to_string());
    }
}

// "Schema Resolution", each rule against fastavro's reading of the same bytes
TEST(Avro, ResolutionAgainstFastavro) {
    SKIP_WITHOUT_FASTAVRO();
    sgcl_test::TempDir dir("avro");
    struct R {
        const char* writer;
        const char* reader;
        const char* datum;
    };
    const R cases[] = {
        // fields reordered, promoted (int to long, long to double, string to bytes), one dropped, one new with its default, one by an alias
        {R"({"type":"record","name":"P","fields":[{"name":"a","type":"int"},{"name":"b","type":"string"},{"name":"c","type":"long"},{"name":"gone","type":"string"},{"name":"old","type":"int"}]})",
         R"({"type":"record","name":"P","fields":[{"name":"c","type":"double"},{"name":"a","type":"long"},{"name":"b","type":"bytes"},
            {"name":"d","type":"string","default":"x"},{"name":"e","type":["null","int"],"default":null},{"name":"renamed","type":"int","aliases":["old"]},
            {"name":"r","type":{"type":"record","name":"In","fields":[{"name":"z","type":"int","default":5}]},"default":{}}]})",
         R"({"a":-5,"b":"é","c":1099511627776,"gone":"skip me","old":42})"},
        // an enum's symbol unknown to the reader: its default
        {R"({"type":"enum","name":"E","symbols":["A","B","C"]})", R"({"type":"enum","name":"E","symbols":["B","Z"],"default":"Z"})", R"("C")"},
        // a union to a plain type and a plain type to a union; an array's items promoted
        {R"(["null","int","string"])", R"(["null","long","string"])", R"({"int":7})"},
        {R"("int")", R"(["null","string","double"])", "3"},
        {R"({"type":"array","items":"int"})", R"({"type":"array","items":"float"})", "[1,2,-3]"},
        {R"({"type":"map","values":"float"})", R"({"type":"map","values":"double"})", R"({"k":0.5})"},
    };
    // a union past 16 branches (found by its index): 18 records, the reader's in the reverse order (each record's
    // field named for it: fastavro takes the first record it can read, not the one of the name); an int into a
    // reader's union of them and "double" before "long" (the first branch it is promoted to)
    std::string many_w = "[", many_r = "[", promoted = "[";
    for (int k = 0; k < 18; ++k) {
        many_w += std::string(k ? "," : "") + R"({"type":"record","name":"W)" + std::to_string(k) + R"(","fields":[{"name":"x)" + std::to_string(k) + R"(","type":"int"}]})";
        many_r += std::string(k ? "," : "") + R"({"type":"record","name":"W)" + std::to_string(17 - k) + R"(","fields":[{"name":"x)" + std::to_string(17 - k) + R"(","type":"long"}]})";
        promoted += R"({"type":"record","name":"W)" + std::to_string(k) + R"(","fields":[{"name":"x","type":"int"}]},)";
    }
    many_w += "]";
    many_r += "]";
    promoted += R"("double","long"])";
    struct Owned {
        std::string writer, reader, datum;
    };
    std::vector<Owned> all;
    for (const auto& c : cases) {
        all.push_back(Owned{c.writer, c.reader, c.datum});
    }
    all.push_back(Owned{many_w, many_r, R"({"W3":{"x3":7}})"});
    all.push_back(Owned{"\"int\"", promoted, "3"});
    int i = 0;
    for (const auto& c : all) {
        auto w = schema(c.writer.c_str());
        auto r = schema(c.reader.c_str());
        ASSERT_TRUE(avro::can_read(r, w)) << avro::can_read(r, w).error();
        auto bytes = avro::encode_json(json::parse(sgcl::string(c.datum)).value(), w).value();
        auto wp = put(dir.path() / ("w" + std::to_string(i) + ".json"), c.writer);   // a schema is read whole: its lines as they are
        auto rp = put(dir.path() / ("r" + std::to_string(i) + ".json"), c.reader);
        auto hp = put(dir.path() / ("h" + std::to_string(i) + ".hex"), to_hex(bytes));
        ++i;
        auto theirs = run("resolve " + wp + " " + rp + " " + hp);
        auto expect = json::parse(sgcl::string(theirs));
        ASSERT_TRUE(expect) << theirs;
        // ours: the datum read with the reader's schema, as a json of its JSON encoding
        auto ours = avro::decode_json(bytes, w, r);
        ASSERT_TRUE(ours) << ours.error().message();
        EXPECT_EQ(ours->to_string(), expect->to_string()) << c.reader;
    }
}

namespace {
    enum class level { low, mid, high };

    struct point {
        int32_t x = 0;
        int64_t y = 0;
        void describe(sgcl::field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
        friend bool operator==(const point&, const point&) = default;
    };

    struct reading {
        sgcl::string name;
        double value = 0;
        bool ok = false;
        level lvl = level::low;
        sgcl::optional<sgcl::string> note;
        sgcl::vector<point> path;
        sgcl::map<sgcl::string, int64_t> counts;
        sgcl::vector<std::byte> raw;
        sgcl::time::datetime at;
        uint16_t small = 0;

        void describe(sgcl::field_list& f) {
            f.add("name", name);
            f.add("value", value);
            f.add("ok", ok);
            f.add("lvl", lvl).names({"LOW", "MID", "HIGH"});
            f.add("note", note);
            f.add("path", path);
            f.add("counts", counts);
            f.add("raw", raw);
            f.add("at", at);
            f.add("small", small);
        }

        friend bool operator==(const reading& a, const reading& b) {
            return a.name == b.name && a.value == b.value && a.ok == b.ok && a.lvl == b.lvl && a.note == b.note && a.path == b.path && a.counts == b.counts
                && a.raw == b.raw && a.at == b.at && a.small == b.small;
        }
    };

    reading sample() {
        reading r;
        r.name = "probe";
        r.value = -2.25;
        r.ok = true;
        r.lvl = level::high;
        r.note = sgcl::string("checked");
        r.path.push_back({1, -2});
        r.path.push_back({3, 4000000000LL});
        r.counts.insert_or_assign(sgcl::string("a"), 1);
        r.raw.push_back(std::byte{0});
        r.raw.push_back(std::byte{0xFF});
        r.at = sgcl::time::datetime::from_unix_micro(1704067200123456, sgcl::time::zone::utc());
        r.small = 65535;
        return r;
    }
}

// A type's schema from its view: a record of its entries (an enum's names
// its symbols, an optional a union with null, a datetime a timestamp in
// microseconds), its values both ways, and fastavro reading what we write
TEST(Avro, TypedValues) {
    auto s = avro_schema::of<reading>({}, "reading");
    EXPECT_EQ(s.canonical(),
              R"({"name":"reading","type":"record","fields":[{"name":"name","type":"string"},{"name":"value","type":"double"},{"name":"ok","type":"boolean"},)"
              R"({"name":"lvl","type":{"name":"lvl","type":"enum","symbols":["LOW","MID","HIGH"]}},{"name":"note","type":["null","string"]},)"
              R"({"name":"path","type":{"type":"array","items":{"name":"point","type":"record","fields":[{"name":"x","type":"int"},{"name":"y","type":"long"}]}}},)"
              R"({"name":"counts","type":{"type":"map","values":"long"}},{"name":"raw","type":"bytes"},{"name":"at","type":"long"},{"name":"small","type":"int"}]})");
    auto r = sample();
    auto bytes = avro::encode(r, s);
    auto back = avro::decode<reading>(bytes, s);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_TRUE(*back == r);
    // the JSON encoding of the same bytes: the value of every field
    auto j = avro::decode_json(bytes, s);
    ASSERT_TRUE(j);
    EXPECT_EQ(j->to_string(), R"({"name":"probe","value":-2.25,"ok":true,"lvl":"HIGH","note":{"string":"checked"},"path":[{"x":1,"y":-2},{"x":3,"y":4000000000}],)"
                              R"("counts":{"a":1},"raw":"\u0000ÿ","at":1704067200123456,"small":65535})");
    // an empty optional: null
    r.note = sgcl::nullopt;
    auto none = avro::decode<reading>(avro::encode(r, s), s);
    ASSERT_TRUE(none);
    EXPECT_FALSE(none->note);
    // a view picks the fields; a mapper reads them
    auto view = sgcl::mapper_view<point>({{"y", &point::y}});
    auto ps = avro_schema::of<point>(view, "P");
    EXPECT_EQ(ps.canonical(), R"({"name":"P","type":"record","fields":[{"name":"y","type":"long"}]})");
    auto pb = avro::encode(point{5, 6}, ps, view);
    EXPECT_EQ(to_hex(pb), "0c");
    auto m = sgcl::mapper<point>({{"y", &point::y, &point::y}});
    EXPECT_EQ(avro::decode<point>(pb, ps, m)->y, 6);
}

namespace {
    struct fixed_pair {
        std::array<int64_t, 2> a{};
        sgcl::vector<std::array<int32_t, 2>> v;
        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("v", v);
        }
    };
}

// A fixed array (std::array) read from an Avro array: its own blocks, at the
// top and inside a sequence's element, in one block or several (the bytes
// derived by hand from the specification's binary encoding: a block's count
// and items, a zero count at the end, a long as its zigzag varint). It read
// the blocks of the array around it, or none (a crash), before DESIGN 1521
TEST(Avro, TypedFixedArraysRead) {
    auto s = schema(R"({"type":"record","name":"F","fields":[{"name":"a","type":{"type":"array","items":"long"}},)"
                    R"({"name":"v","type":{"type":"array","items":{"type":"array","items":"int"}}}]})");
    // a = [5, -1] in one block; v = [[1, 2], [3, 4]], each in one block
    const std::string whole = "040a0100" "04" "04020400" "04060800" "00";
    auto r = avro::decode<fixed_pair>(unhex(whole), s);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->a[0], 5);
    EXPECT_EQ(r->a[1], -1);
    ASSERT_EQ(r->v.size(), 2u);
    EXPECT_EQ(r->v[0][0], 1);
    EXPECT_EQ(r->v[0][1], 2);
    EXPECT_EQ(r->v[1][0], 3);
    EXPECT_EQ(r->v[1][1], 4);
    EXPECT_EQ(to_hex(avro::encode(*r, s)), whole);
    // a in two blocks of one item; v empty
    auto split = avro::decode<fixed_pair>(unhex("020a020100" "00"), s);
    ASSERT_TRUE(split) << split.error().message();
    EXPECT_EQ(split->a[0], 5);
    EXPECT_EQ(split->a[1], -1);
    EXPECT_TRUE(split->v.empty());
    // an array shorter or longer than the type's
    auto shorter = avro::decode<fixed_pair>(unhex("020a00" "00"), s);
    ASSERT_FALSE(shorter);
    EXPECT_EQ(shorter.error().code(), errc::type_mismatch);
    auto longer = avro::decode<fixed_pair>(unhex("060a0102" "00" "00"), s);
    ASSERT_FALSE(longer);
    EXPECT_EQ(longer.error().code(), errc::type_mismatch);
}

TEST(Avro, TypedValuesReadByFastavro) {
    SKIP_WITHOUT_FASTAVRO();
    sgcl_test::TempDir dir("avro");
    auto s = avro_schema::of<reading>({}, "reading");
    auto sp = put(dir.path() / "s.json", std::string(s.to_string().as_string_view()));
    auto hp = put(dir.path() / "h.hex", to_hex(avro::encode(sample(), s)));
    auto theirs = run("decode " + sp + " " + hp);
    auto ours = avro::decode_json(avro::encode(sample(), s), s);
    auto expect = json::parse(sgcl::string(theirs));
    ASSERT_TRUE(expect) << theirs;
    EXPECT_EQ(expect->to_string(), ours->to_string());
}

// The writer's mistakes against the schema: std::invalid_argument naming the field
TEST(Avro, TypedMismatchesThrow) {
    auto s = schema(R"({"type":"record","name":"P","fields":[{"name":"x","type":"string"},{"name":"y","type":"long"}]})");
    try {
        (void)avro::encode(point{1, 2}, s);
        FAIL() << "no throw";
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("/x"), std::string::npos) << e.what();
    }
    auto narrow = schema(R"({"type":"record","name":"P","fields":[{"name":"x","type":"int"},{"name":"y","type":"int"}]})");
    EXPECT_THROW((void)avro::encode(point{1, int64_t(1) << 40}, narrow), std::invalid_argument);
    auto missing = schema(R"({"type":"record","name":"P","fields":[{"name":"x","type":"int"},{"name":"z","type":"int"}]})");
    EXPECT_THROW((void)avro::encode(point{1, 2}, missing), std::invalid_argument);
    auto defaulted = schema(R"({"type":"record","name":"P","fields":[{"name":"x","type":"int"},{"name":"z","type":"int","default":9}]})");
    EXPECT_EQ(to_hex(avro::encode(point{1, 2}, defaulted)), "0212");
    EXPECT_THROW((void)avro::encode(point{}, avro_schema()), std::invalid_argument);
}

// The decoder's refusals: each at its byte, with its code
TEST(Avro, DecodingRefusals) {
    auto longs = schema(R"("long")");
    auto check = [](const sgcl::expected<json, error>& r, errc code) {
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), code) << r.error().message();
    };
    check(avro::decode_json(unhex(""), longs), errc::unexpected_end);
    check(avro::decode_json(unhex("80"), longs), errc::unexpected_end);
    check(avro::decode_json(unhex("ffffffffffffffffff7f"), longs), errc::out_of_range);    // a 10-byte varint past 64 bits
    check(avro::decode_json(unhex("ffffffffffffffffffff01"), longs), errc::out_of_range);  // 11 bytes
    check(avro::decode_json(unhex("0200"), longs), errc::syntax);                         // bytes past the datum
    check(avro::decode_json(unhex("8080808010"), schema(R"("int")")), errc::out_of_range); // past 32 bits
    check(avro::decode_json(unhex("02"), schema(R"("boolean")")), errc::syntax);
    check(avro::decode_json(unhex("06"), schema(R"(["null","string"])")), errc::out_of_range);
    check(avro::decode_json(unhex("06"), schema(R"({"type":"enum","name":"E","symbols":["A","B"]})")), errc::out_of_range);
    check(avro::decode_json(unhex("04ff"), schema(R"("string")")), errc::unexpected_end);
    check(avro::decode_json(unhex("02ff"), schema(R"("string")")), errc::invalid_utf8);
    check(avro::decode_json(unhex("01"), schema(R"("string")")), errc::syntax);            // a negative length
    // a count past max_items (2^24): 2^30 longs in 6 bytes, refused before anything is made
    check(avro::decode_json(unhex("8080808008"), schema(R"({"type":"array","items":"long"})")), errc::limit_exceeded);
    // a count the bytes cannot hold: 2^20 longs in 5 bytes
    check(avro::decode_json(unhex("8080800102"), schema(R"({"type":"array","items":"long"})")), errc::unexpected_end);
    // nulls take no bytes: a datum holds 1024 and one more each 8 bytes of its
    // data (3 bytes here: 1024); 2^20 of them refused, 1024 read, 1025 refused
    check(avro::decode_json(unhex("8080800100"), schema(R"({"type":"array","items":"null"})")), errc::limit_exceeded);
    auto many = avro::decode_json(unhex("801000"), schema(R"({"type":"array","items":"null"})"));
    ASSERT_TRUE(many) << many.error().message();   // 1024: zig-zag 2048 is 80 10
    EXPECT_EQ(many->size(), 1024u);
    check(avro::decode_json(unhex("821000"), schema(R"({"type":"array","items":"null"})")), errc::limit_exceeded);   // 1025
    // max_items, max_bytes, max_depth
    avro_options few;
    few.max_items = 2;
    check(avro::decode_json(unhex("0602040600"), schema(R"({"type":"array","items":"long"})"), few), errc::limit_exceeded);
    avro_options small;
    small.max_bytes = 2;
    check(avro::decode_json(unhex("06616263"), schema(R"("string")"), small), errc::limit_exceeded);
    auto list = schema(R"({"type":"record","name":"N","fields":[{"name":"next","type":["null","N"]}]})");
    std::string deep;
    for (int i = 0; i < 100; ++i) deep += "02";
    deep += "00";
    check(avro::decode_json(unhex(deep), list), errc::depth_limit);
    avro_options deeper;
    deeper.max_depth = 512;
    EXPECT_TRUE(avro::decode_json(unhex(deep), list, deeper));
}

TEST(Avro, SchemasRefused) {
    for (const char* bad : {"", "{", "1", R"("nothing")", R"({"type":"record","name":"R"})", R"({"type":"record","name":"1R","fields":[]})",
                            R"({"type":"record","name":"R","fields":[{"name":"a","type":"int"},{"name":"a","type":"int"}]})",
                            R"({"type":"enum","name":"E","symbols":["A","A"]})", R"({"type":"enum","name":"E","symbols":["A"],"default":"B"})",
                            R"({"type":"fixed","name":"F","size":-1})", R"(["int","int"])", R"(["int",["string"]])", R"({"type":"array"})",
                            R"({"type":"record","name":"R","fields":[{"name":"a","type":"R2"}]})", R"([{"type":"fixed","name":"F","size":1},"F","F"])"}) {
        auto s = avro_schema::parse(sgcl::string(bad));
        EXPECT_FALSE(s) << bad;
        if (!s) {
            EXPECT_NE(s.error().code(), errc{}) << bad;
        }
    }
    // parse's error, as every literal constructor of the module throws; on
    // 7348e34ea std::invalid_argument (the module review's D1)
    try {
        avro_schema refused(sgcl::string("{}"));
        ADD_FAILURE() << "constructed";
    } catch (const sgcl::bad_expected_access<error>& e) {
        auto parsed = avro_schema::parse(sgcl::string("{}"));
        ASSERT_FALSE(parsed);
        EXPECT_EQ(e.error().code(), parsed.error().code());
        EXPECT_EQ(e.error().message(), parsed.error().message());
    }
    // an invalid logical type is the underlying type (spec, "Logical Types")
    auto s = schema(R"({"type":"bytes","logicalType":"decimal","precision":2,"scale":3})");
    EXPECT_EQ(s.canonical(), R"("bytes")");
    EXPECT_EQ(schema(R"({"type":"string","logicalType":"nobody-knows"})").canonical(), R"("string")");
    avro_schema empty;
    EXPECT_FALSE(empty);
    EXPECT_EQ(empty.canonical(), "");
    EXPECT_EQ(empty.fingerprint(), 0u);
    EXPECT_FALSE(avro::decode_json(unhex("00"), empty));
}

namespace {
    // A decimal as the one field of a record: a program's text read and written at its scale
    struct amount {
        sgcl::string v;
        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    avro_schema amount_schema(const std::string& decimal) {
        return schema((R"({"type":"record","name":"A","fields":[{"name":"v","type":)" + decimal + "}]}").c_str());
    }

    sgcl::vector<std::byte> amount_bytes(const char* text, const std::string& decimal) {
        return avro::encode(amount{sgcl::string(text)}, amount_schema(decimal));
    }
}

// A decimal's precision or scale past 2^31 - 1: the schema refused (the
// spec bounds neither; the nodes keep them as int32, where a scale of 2^31
// was a negative one, and encoding "1" then threw std::length_error from
// digits.resize). A scale given that is no integer makes the decimal invalid
// (spec, "Logical Types": the underlying type), it was read as scale 0
TEST(Avro, DecimalPrecisionAndScalePast32BitsRefused) {
    for (const char* bad : {R"({"type":"bytes","logicalType":"decimal","precision":4294967296,"scale":2147483648})",
                            R"({"type":"bytes","logicalType":"decimal","precision":3000000000,"scale":2})",
                            R"({"type":"bytes","logicalType":"decimal","precision":1e30,"scale":1.5})",
                            R"({"type":"fixed","name":"F","size":16,"logicalType":"decimal","precision":2147483648})"}) {
        auto s = avro_schema::parse(sgcl::string(bad));
        EXPECT_FALSE(s) << bad;
        if (!s) {
            EXPECT_EQ(s.error().code(), errc::invalid_value) << bad;
        }
    }
    EXPECT_TRUE(avro_schema::parse(sgcl::string(R"({"type":"bytes","logicalType":"decimal","precision":2147483647,"scale":2147483647})")));
    // the byte 7b (123): a decimal's text at its scale, or the bytes read as a text where the decimal is invalid
    auto text = [](const char* schema_text) {
        auto r = avro::decode<amount>(unhex("027b"), amount_schema(schema_text));
        return r ? std::string(r->v.as_string_view()) : "error: " + std::string(r.error().message().as_string_view());
    };
    EXPECT_EQ(text(R"({"type":"bytes","logicalType":"decimal","precision":5})"), "123");
    EXPECT_EQ(text(R"({"type":"bytes","logicalType":"decimal","precision":5,"scale":2.0})"), "1.23");
    EXPECT_EQ(text(R"({"type":"bytes","logicalType":"decimal","precision":5,"scale":"2"})"), "{");
    EXPECT_EQ(text(R"({"type":"bytes","logicalType":"decimal","precision":5,"scale":2.5})"), "{");
}

// A decimal's text written at its scale: the zeros the scale adds count in
// the 3072 digits a decimal's text holds (a scale of 2^31 - 1 made 2^31
// digits and multiplied each into the bytes made so far: no end)
TEST(Avro, DecimalEncodingOfAnyScaleCostsItsDigits) {
    ASSERT_THROW((void)amount_bytes("1", R"({"type":"bytes","logicalType":"decimal","precision":100000,"scale":4000})"), std::invalid_argument);
    EXPECT_THROW((void)amount_bytes("1", R"({"type":"bytes","logicalType":"decimal","precision":2147483647,"scale":2147483647})"), std::invalid_argument);
    // 3071: the scale's zeros and the one digit, 3072
    EXPECT_EQ(to_hex(amount_bytes("0", R"({"type":"bytes","logicalType":"decimal","precision":100000,"scale":3071})")), "0200");
    EXPECT_THROW((void)amount_bytes("0.0", R"({"type":"bytes","logicalType":"decimal","precision":100000,"scale":3072})"), std::invalid_argument);
}

// A decimal read at its scale: a scale past 3071 refused (its text would be
// past 3072 digits; a scale of 2^31 - 1 made 2 GB of zeros from 2 bytes)
TEST(Avro, DecimalDecodingOfAnyScaleCostsItsDigits) {
    auto r = avro::decode<amount>(unhex("027b"), amount_schema(R"({"type":"bytes","logicalType":"decimal","precision":100000,"scale":4000})"));
    ASSERT_FALSE(r) << r->v.size();
    EXPECT_EQ(r.error().code(), errc::limit_exceeded) << r.error().message();
    auto w = avro::decode<amount>(unhex("027b"), amount_schema(R"({"type":"bytes","logicalType":"decimal","precision":2147483647,"scale":2147483647})"));
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), errc::limit_exceeded) << w.error().message();
    // 3071: "0." and 3068 zeros before 123
    auto t = avro::decode<amount>(unhex("027b"), amount_schema(R"({"type":"bytes","logicalType":"decimal","precision":100000,"scale":3071})"));
    ASSERT_TRUE(t) << t.error().message();
    std::string v(t->v.as_string_view());
    EXPECT_EQ(v.size(), 3073u);
    EXPECT_EQ(v.substr(0, 2), "0.");
    EXPECT_EQ(v.find_first_not_of('0', 2), 3070u);
    EXPECT_EQ(v.substr(3070), "123");
}

// can_read: the resolution's rules on the schemas; its first reason
TEST(Avro, CanRead) {
    auto w = schema(R"({"type":"record","name":"R","fields":[{"name":"a","type":"string"}]})");
    auto r = schema(R"({"type":"record","name":"R","fields":[{"name":"a","type":"int"}]})");
    auto no = avro::can_read(r, w);
    ASSERT_FALSE(no);
    EXPECT_NE(std::string(no.error().as_string_view()).find("string"), std::string::npos) << no.error();
    auto renamed = schema(R"({"type":"record","name":"Other","fields":[{"name":"a","type":"string"}]})");
    EXPECT_FALSE(avro::can_read(renamed, w));
    auto aliased = schema(R"({"type":"record","name":"Other","aliases":["R"],"fields":[{"name":"a","type":"string"}]})");
    EXPECT_TRUE(avro::can_read(aliased, w));
    auto need = schema(R"({"type":"record","name":"R","fields":[{"name":"a","type":"string"},{"name":"b","type":"int"}]})");
    EXPECT_FALSE(avro::can_read(need, w));
    EXPECT_TRUE(avro::can_read(w, need));   // the writer's extra field is passed over
    auto e1 = schema(R"({"type":"enum","name":"E","symbols":["A","B"]})");
    auto e2 = schema(R"({"type":"enum","name":"E","symbols":["A"]})");
    EXPECT_FALSE(avro::can_read(e2, e1));
    EXPECT_TRUE(avro::can_read(e1, e2));
    auto list = schema(R"({"type":"record","name":"N","fields":[{"name":"next","type":["null","N"]}]})");
    EXPECT_TRUE(avro::can_read(list, list));   // a recursive pair walked once
    EXPECT_FALSE(avro::can_read(avro_schema(), w));
    // and decoding with resolution refuses the same data alike
    auto bytes = avro::encode_json(json::parse(sgcl::string(R"({"a":"x"})")).value(), w).value();
    auto refused = avro::decode_json(bytes, w, r);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), errc::type_mismatch);
}

namespace {
    // A record W of n null fields f0..f(n-1) and a field e: an array of the
    // enum E of n symbols s0..s(n-1); as the reader's (reader true): the
    // fields in the reverse order, each odd one renamed g<i> with the alias
    // f<i>, the symbols in the reverse order
    std::string wide_schema(size_t n, bool reader) {
        std::string s = R"({"type":"record","name":"W","fields":[)";
        for (size_t k = 0; k < n; ++k) {
            size_t i = reader ? n - 1 - k : k;
            std::string f = "f" + std::to_string(i);
            s += reader && i % 2 ? R"({"name":"g)" + std::to_string(i) + R"(","aliases":[")" + f + R"("],"type":"null"},)"
                                 : R"({"name":")" + f + R"(","type":"null"},)";
        }
        s += R"({"name":"e","type":{"type":"array","items":{"type":"enum","name":"E","symbols":[)";
        for (size_t k = 0; k < n; ++k) {
            s += (k ? ",\"s" : "\"s") + std::to_string(reader ? n - 1 - k : k) + "\"";
        }
        return s + "]}}}]}";
    }

    // A long as the spec's zig-zag varint
    void put_varint(sgcl::vector<std::byte>& out, int64_t v) {
        uint64_t z = (uint64_t(v) << 1) ^ uint64_t(v >> 63);
        while (z >= 0x80) {
            out.push_back(std::byte(z | 0x80));
            z >>= 7;
        }
        out.push_back(std::byte(z));
    }

    // Its datum (spec, "Binary Encoding"): the null fields take no bytes;
    // the array one block of n, every symbol's index once, s0 first, then 0
    sgcl::vector<std::byte> wide_datum(size_t n) {
        sgcl::vector<std::byte> d;
        put_varint(d, int64_t(n));
        for (size_t i = 0; i < n; ++i) {
            put_varint(d, int64_t(i));
        }
        d.push_back(std::byte(0));
        return d;
    }

    struct SchemaPair {
        avro_schema writer;
        avro_schema reader;
        sgcl::vector<std::byte> datum;
    };

    SchemaPair wide_pair(size_t n) {
        return SchemaPair{schema(wide_schema(n, false).c_str()), schema(wide_schema(n, true).c_str()), wide_datum(n)};
    }

    struct labels {
        sgcl::vector<sgcl::string> v;

        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };
}

// A union's branches checked for two of one type by a sort of their names:
// a union of n named types costs n log n compares, not n^2 / 2 (a scan of
// the branches before each). On 1f5eedf4f: ratio 9.78 (n 1024 to 4096); now 4.05 (n 4096)
TEST(Avro, UnionOfManyNamedTypesParsedInLinearTime) {
    auto gen = [](size_t n) {
        std::string s = "[\"null\"";
        for (size_t i = 0; i < n; ++i) {
            s += R"(,{"type":"fixed","name":"a_branch_of_a_large_union_)" + std::to_string(i) + R"(","size":1})";
        }
        return sgcl::string(s + "]");
    };
    EXPECT_LINEAR(gen, [](const sgcl::string& s) { return avro_schema::parse(s).has_value(); }, linearity::Options{.n = 256, .max_n = 1 << 18});
    // and still refused with two of one name, or two of one unnamed kind
    EXPECT_FALSE(avro_schema::parse(sgcl::string(R"(["null",{"type":"fixed","name":"A","size":1},"int",{"type":"fixed","name":"B","size":1},"A"])")));
    EXPECT_FALSE(avro_schema::parse(sgcl::string(R"(["null","int",{"type":"array","items":"int"},"long",{"type":"array","items":"long"}])")));
}

// can_read of records of n fields and enums of n symbols: each reader's
// field and each writer's symbol found by a binary search of the other
// side's sorted names, not a scan of its fields or symbols (n^2 compares).
// On 1f5eedf4f: ratio 13.72 (n 1024 to 4096); now 4.42 (n 16384)
TEST(Avro, CanReadOfLargeRecordsAndEnumsInLinearTime) {
    auto gen = [](size_t n) { return wide_pair(n); };
    EXPECT_LINEAR(gen, [](const SchemaPair& p) { return bool(avro::can_read(p.reader, p.writer)); }, linearity::Options{.n = 256, .max_n = 1 << 17});
    auto p = wide_pair(100);
    EXPECT_TRUE(avro::can_read(p.reader, p.writer));
    // a reader's symbol missing from the writer's is fine; a writer's missing from the reader's (no default) is not
    auto fewer = schema(R"({"type":"enum","name":"E","symbols":["s0","s1","s2","s3","s4","s5","s6","s7","s8","s9","s10","s11","s12","s13","s14","s15","s16"]})");
    auto more = schema(R"({"type":"enum","name":"E","symbols":["s16","s15","s14","s13","s12","s11","s10","s9","s8","s7","s6","s5","s4","s3","s2","s1","s0","s17"]})");
    EXPECT_TRUE(avro::can_read(more, fewer));
    EXPECT_FALSE(avro::can_read(fewer, more));
}

// Decoding with resolution: a writer's record of n fields mapped to the
// reader's by its indexes, an enum value by a binary search of the
// reader's symbols: not n^2 compares a record, n a value. On 1f5eedf4f:
// ratio 13.42 (n 1024 to 4096); now 4.30 (n 16384)
TEST(Avro, ResolutionOfLargeRecordsAndEnumsInLinearTime) {
    auto gen = [](size_t n) { return wide_pair(n); };
    EXPECT_LINEAR(gen, [](const SchemaPair& p) { return avro::decode_json(p.datum, p.writer, p.reader).has_value(); },
                  linearity::Options{.n = 256, .max_n = 1 << 17});
    // the reader's view, by hand: its fields in its order (g<i> for an odd i), the same symbols
    const size_t n = 40;
    auto p = wide_pair(n);
    auto j = avro::decode_json(p.datum, p.writer, p.reader);
    ASSERT_TRUE(j) << j.error().message();
    std::string want = "{";
    for (size_t k = 0; k < n; ++k) {
        size_t i = n - 1 - k;
        want += std::string(i % 2 ? "\"g" : "\"f") + std::to_string(i) + "\":null,";
    }
    want += "\"e\":[";
    for (size_t i = 0; i < n; ++i) {
        want += (i ? ",\"s" : "\"s") + std::to_string(i) + "\"";
    }
    want += "]}";
    EXPECT_EQ(std::string(j->to_string().as_string_view()), want);
    // a writer's field matched by the first reader's field holding its name or alias (here the alias of g0 before f0's name)
    std::string w = R"({"type":"record","name":"R","fields":[)", r = w;
    for (int i = 0; i < 20; ++i) {
        w += (i ? "," : "") + std::string(R"({"name":"f)") + std::to_string(i) + R"(","type":"int"})";
        r += (i ? "," : "") + std::string(R"({"name":"g)") + std::to_string(i) + R"(","aliases":["f)" + std::to_string(i) + R"("],"type":"int"})";
    }
    w += "]}";
    r += R"(,{"name":"f0","type":"int","default":-1}]})";
    auto ws = schema(w.c_str());
    auto rs = schema(r.c_str());
    std::string datum = "{";
    for (int i = 0; i < 20; ++i) {
        datum += (i ? ",\"f" : "\"f") + std::to_string(i) + "\":" + std::to_string(i * 10);
    }
    auto bytes = avro::encode_json(json::parse(sgcl::string(datum + "}")).value(), ws).value();
    auto back = avro::decode_json(bytes, ws, rs);
    ASSERT_TRUE(back) << back.error().message();
    std::string read = "{";
    for (int i = 0; i < 20; ++i) {
        read += "\"g" + std::to_string(i) + "\":" + std::to_string(i * 10) + ",";
    }
    EXPECT_EQ(std::string(back->to_string().as_string_view()), read + "\"f0\":-1}");
}

// An enum value of the JSON encoding or of a typed value's text found by a
// binary search of the symbols past 16: n values of n symbols cost n log n
// compares, not n^2 / 2. On 1f5eedf4f: ratio 21.44 (JSON) and 21.96 (typed),
// n 2048 to 8192; now 4.22 and 4.32 (n 16384, 32768)
TEST(Avro, EnumValuesOfManySymbolsEncodedInLinearTime) {
    struct Labels {
        avro_schema s;
        labels l;
        sgcl::vector<std::byte> datum;
    };
    auto gen = [](size_t n) {
        std::string s = R"({"type":"record","name":"L","fields":[{"name":"v","type":{"type":"array","items":{"type":"enum","name":"E","symbols":[)";
        Labels p;
        for (size_t i = 0; i < n; ++i) {
            s += (i ? ",\"s" : "\"s") + std::to_string(i) + "\"";
            p.l.v.push_back(sgcl::string("s" + std::to_string(n - 1 - i)));
        }
        p.s = schema((s + "]}}}]}").c_str());
        p.datum = avro::encode(p.l, p.s);
        return p;
    };
    EXPECT_LINEAR(gen, [](const Labels& p) { return avro::encode_json(avro::decode_json(p.datum, p.s).value(), p.s).has_value(); },
                  linearity::Options{.n = 256, .max_n = 1 << 17});
    EXPECT_LINEAR(gen, [](const Labels& p) { return avro::encode(p.l, p.s).size(); }, linearity::Options{.n = 256, .max_n = 1 << 17});
    // the index of each symbol, by hand: s(n-1-i) at i
    auto p = gen(40);
    auto j = avro::decode_json(p.datum, p.s);
    ASSERT_TRUE(j);
    EXPECT_EQ(std::string((*j)["v"][0].to_string().as_string_view()), "\"s39\"");
    EXPECT_EQ(std::string((*j)["v"][39].to_string().as_string_view()), "\"s0\"");
    EXPECT_EQ(to_hex(p.datum).substr(0, 8), "504e4c4a");   // a block of 40, then the indexes 39, 38, 37 as zig-zag varints
    auto e = avro::encode_json(json::parse(sgcl::string(R"({"v":["s40"]})")).value(), p.s);
    EXPECT_FALSE(e);
}

namespace {
    // An array of a union of n empty records W0..W(n-1) (text: a branch
    // "string" after them); as the reader's (reader true): the records in
    // the reverse order, named R<i>, each with the alias W<i>
    std::string union_schema(size_t n, bool reader, bool text = false) {
        std::string s = R"({"type":"array","items":[)";
        for (size_t k = 0; k < n; ++k) {
            size_t i = reader ? n - 1 - k : k;
            s += k ? "," : "";
            s += reader ? R"({"type":"record","name":"R)" + std::to_string(i) + R"(","aliases":["W)" + std::to_string(i) + R"("],"fields":[]})"
                        : R"({"type":"record","name":"W)" + std::to_string(i) + R"(","fields":[]})";
        }
        return s + (text ? R"(,"string"]})" : "]}");
    }

    // Values of such a union (spec, "Binary Encoding"): one block of
    // indexes.size(), each value its branch's index (an empty record takes
    // no bytes), then the end 0
    sgcl::vector<std::byte> branch_values(const std::vector<size_t>& indexes) {
        sgcl::vector<std::byte> d;
        put_varint(d, int64_t(indexes.size()));
        for (size_t i : indexes) {
            put_varint(d, int64_t(i));
        }
        d.push_back(std::byte(0));
        return d;
    }

    SchemaPair union_pair(size_t n, const std::vector<size_t>& indexes) {
        return SchemaPair{schema(union_schema(n, false).c_str()), schema(union_schema(n, true).c_str()), branch_values(indexes)};
    }
}

// A datum costs its own bytes, whatever its schemas' size: a union's value
// finds the reader's branch (here through an alias, the branches in the
// reverse order) by the union's index, once a call (the plan of the pair);
// encode_json a branch by its name, a typed value the first branch of its
// kind (each type's first kept): 256 values cost about the same at n
// branches and at 4n. On 804913414 each value scanned the branches
// (matching each, making each one's name, weighing each): ratios 4.21,
// 4.71 and 3.97 (n 1024, 2048 and 4096 to 4n); now 1.01, 1.08 and 1.04
// (n 4096 to 16384)
TEST(Avro, ADatumCostsItsBytesWhateverTheSchemasSize) {
    constexpr size_t Values = 256;
    const linearity::Options flat{.n = 64, .max_ratio = 2, .max_n = 1 << 14};
    auto resolved = [](size_t n) { return union_pair(n, std::vector<size_t>(Values, 0)); };
    EXPECT_LINEAR(resolved, [](const SchemaPair& p) { return avro::decode_json(p.datum, p.writer, p.reader).has_value(); }, flat);
    struct Named {
        avro_schema s;
        json value;
    };
    auto named = [](size_t n) {
        std::string v = "[";
        for (size_t i = 0; i < Values; ++i) {
            v += std::string(i ? "," : "") + R"({"W)" + std::to_string(n - 1) + R"(":{}})";
        }
        return Named{schema(union_schema(n, false).c_str()), json::parse(sgcl::string(v + "]")).value()};
    };
    EXPECT_LINEAR(named, [](const Named& p) { return avro::encode_json(p.value, p.s).has_value(); }, flat);
    struct Typed {
        avro_schema s;
        labels l;
    };
    auto typed = [](size_t n) {
        Typed t{schema((R"({"type":"record","name":"L","fields":[{"name":"v","type":)" + union_schema(n, false, true) + "}]}").c_str()), {}};
        for (size_t i = 0; i < Values; ++i) {
            t.l.v.push_back(sgcl::string("x"));
        }
        return t;
    };
    EXPECT_LINEAR(typed, [](const Typed& t) { return avro::encode(t.l, t.s).size(); }, flat);
    // by hand, through the union's index (20 branches) and by a scan (3):
    // W0 is the reader's R0, its last branch, by R0's alias
    for (size_t n : {size_t(20), size_t(3)}) {
        auto p = union_pair(n, {0, 0});
        auto j = avro::decode_json(p.datum, p.writer, p.reader);
        ASSERT_TRUE(j) << j.error().message();
        EXPECT_EQ(std::string(j->to_string().as_string_view()), R"([{"R0":{}},{"R0":{}}])");
        auto w = schema(union_schema(n, false).c_str());
        std::string last = "W" + std::to_string(n - 1);
        auto e = avro::encode_json(json::parse(sgcl::string(R"([{")" + last + R"(":{}},{"W0":{}}])")).value(), w);
        ASSERT_TRUE(e) << e.error().message();
        EXPECT_EQ(to_hex(*e), to_hex(branch_values({n - 1, 0})));   // a block of 2: the indexes n - 1 and 0
        EXPECT_FALSE(avro::encode_json(json::parse(sgcl::string(R"([{"R0":{}}])")).value(), w));   // no branch of that name
        auto t = schema((R"({"type":"record","name":"L","fields":[{"name":"v","type":)" + union_schema(n, false, true) + "}]}").c_str());
        labels l;
        l.v.push_back(sgcl::string("x"));
        sgcl::vector<std::byte> want;
        put_varint(want, 1);
        put_varint(want, int64_t(n));   // the branch "string", after the n records
        put_varint(want, 1);
        want.push_back(std::byte('x'));
        want.push_back(std::byte(0));
        EXPECT_EQ(to_hex(avro::encode(l, t)), to_hex(want));
    }
    // promotions into a union of 20 records and "double" before "long": an
    // int is read as the first branch it is promoted to (spec, "Schema
    // Resolution"), the double (index 20); a string as none of them
    std::string reader = "[";
    for (int i = 0; i < 20; ++i) {
        reader += R"({"type":"record","name":"R)" + std::to_string(i) + R"(","fields":[]},)";
    }
    auto rs = schema((reader + R"("double","long","bytes"])").c_str());
    auto three = avro::decode_json(sgcl::vector<std::byte>{std::byte(6)}, schema(R"("int")"), rs);
    ASSERT_TRUE(three) << three.error().message();
    EXPECT_EQ(std::string(three->to_string().as_string_view()), R"({"double":3})");
    auto text = avro::decode_json(sgcl::vector<std::byte>{std::byte(2), std::byte('a')}, schema(R"("string")"), rs);
    ASSERT_TRUE(text) << text.error().message();
    EXPECT_EQ(std::string(text->to_string().as_string_view()), R"({"bytes":"a"})");
    EXPECT_FALSE(avro::decode_json(sgcl::vector<std::byte>{std::byte(1)}, schema(R"("boolean")"), rs));
}

// n values of a union of n branches, each a branch of its own, read through
// a reader's: n pairs of the plan made once each, n log n, not n^2 (each
// value a scan of the reader's branches). On 804913414: ratio 15.79 (n 512
// to 2048); now 4.48 (n 4096 to 16384)
TEST(Avro, ValuesOfEveryBranchOfALargeUnionResolvedInLinearTime) {
    auto gen = [](size_t n) {
        std::vector<size_t> every(n);
        for (size_t i = 0; i < n; ++i) {
            every[i] = i;
        }
        return union_pair(n, every);
    };
    EXPECT_LINEAR(gen, [](const SchemaPair& p) { return avro::decode_json(p.datum, p.writer, p.reader).has_value(); },
                  linearity::Options{.n = 256, .max_n = 1 << 16});
    auto p = gen(18);
    auto j = avro::decode_json(p.datum, p.writer, p.reader);
    ASSERT_TRUE(j) << j.error().message();
    EXPECT_EQ(std::string((*j)[17].to_string().as_string_view()), R"({"R17":{}})");
    EXPECT_EQ(std::string((*j)[0].to_string().as_string_view()), R"({"R0":{}})");
}

namespace {
    // A writer whose k fields share one record Wrap of a union of k records
    // a<i>.T, and a reader whose k fields each define a record b<j>.Wrap of
    // a union of b<j>.T alone: each a<i>.T is read as each b<j>.T (the same
    // unqualified name), k^2 pairs of types from about 165 bytes of text a
    // field. Its datum: the branch a<pick>.T in every field
    SchemaPair crossed(size_t k, size_t pick = 0) {
        std::string w = R"({"type":"record","name":"Root","fields":[{"name":"f0","type":{"type":"record","name":"Wrap","fields":[{"name":"u","type":[)";
        for (size_t i = 0; i < k; ++i) {
            w += std::string(i ? "," : "") + R"({"type":"record","name":"a)" + std::to_string(i) + R"(.T","fields":[]})";
        }
        w += "]}]}}";
        std::string r = R"({"type":"record","name":"Root","fields":[)";
        sgcl::vector<std::byte> datum;
        for (size_t j = 0; j < k; ++j) {
            if (j) {
                w += R"(,{"name":"f)" + std::to_string(j) + R"(","type":"Wrap"})";
            }
            std::string ns = "b" + std::to_string(j);
            r += std::string(j ? "," : "") + R"({"name":"f)" + std::to_string(j) + R"(","type":{"type":"record","name":")" + ns +
                 R"(.Wrap","fields":[{"name":"u","type":[{"type":"record","name":")" + ns + R"(.T","fields":[]}]}]}})";
            put_varint(datum, int64_t(pick));
        }
        return SchemaPair{schema((w + "]}").c_str()), schema((r + "]}").c_str()), datum};
    }
}

// can_read of two schemas whose types pair each with each (crossed above):
// the pairs made once each and their work bounded by 16 steps a byte of
// the two texts (a pair 16), so linear: past the bound the answer is no,
// with the reason. Decoding a datum makes the pairs it reaches alone. On
// 804913414: ratio 17.24 (n 256 to 1024: k^2 pairs); now 4.14 (n 256)
TEST(Avro, CanReadOfSchemasPairingEveryTypeBoundedByTheirTexts) {
    EXPECT_LINEAR([](size_t k) { return crossed(k); }, [](const SchemaPair& p) { return bool(avro::can_read(p.reader, p.writer)); },
                  linearity::Options{.n = 256, .max_n = 1 << 12});
    auto few = crossed(8);
    EXPECT_TRUE(avro::can_read(few.reader, few.writer));
    auto many = crossed(512, 7);
    auto no = avro::can_read(many.reader, many.writer);
    ASSERT_FALSE(no);
    EXPECT_NE(std::string(no.error().as_string_view()).find("past 16 steps a byte of their texts"), std::string::npos) << no.error();
    // the datum's pairs: Root, then a field's Wrap, union, a7.T and b<j>.T, k times
    auto j = avro::decode_json(many.datum, many.writer, many.reader);
    ASSERT_TRUE(j) << j.error().message();
    EXPECT_EQ(std::string((*j)["f0"].to_string().as_string_view()), R"({"u":{"b0.T":{}}})");
    EXPECT_EQ(std::string((*j)["f511"].to_string().as_string_view()), R"({"u":{"b511.T":{}}})");
}

// The plan's memory is bounded with its work: a pair a byte of the texts
// at most, about 100 bytes each with its index. Measured (Debug, the final
// code) 11731.5 B at the peak and 13496.9 B allocated a field of crossed
// (a unit, about 190 bytes of the two texts): a call's plan keeps its lists
// in the thread's lent scratch, plain memory given back when the call
// returns (DESIGN 919; 29176.9 B at the peak while they were managed, each
// block counted until its collection, and 20176.9 and 30154.4 B while they
// were std::vectors); the bounds those of the std::vectors' form, 24000 and
// 36000. On 804913414 the walk's set of pairs grew with k^2: x15.97 at 4k,
// 245872 bytes a unit
TEST(Avro, CanReadMemoryBoundedByTheTexts) {
    EXPECT_MEMORY_LINEAR([](size_t k) { return crossed(k); }, [](const SchemaPair& p) { return bool(avro::can_read(p.reader, p.writer)); },
                         memory_linearity::Options{.n = 512, .peak_per_unit = 24000, .allocated_per_unit = 36000});
}

// A record of n fields from a json object of n members (in the reverse
// order): each field found by the object's index, not a scan of its
// members (n^2 / 2). On 804913414: ratio 21.11 (n 2048 to 8192); now 4.08
// (n 32768)
TEST(Avro, RecordsOfManyFieldsEncodedFromJsonInLinearTime) {
    struct Wide {
        avro_schema s;
        json value;
    };
    auto gen = [](size_t n) {
        std::string s = R"({"type":"record","name":"R","fields":[)", v = "{";
        for (size_t i = 0; i < n; ++i) {
            s += std::string(i ? "," : "") + R"({"name":"f)" + std::to_string(i) + R"(","type":"int"})";
            v += std::string(i ? "," : "") + "\"f" + std::to_string(n - 1 - i) + "\":" + std::to_string(n - 1 - i);
        }
        return Wide{schema((s + "]}").c_str()), json::parse(sgcl::string(v + "}")).value()};
    };
    EXPECT_LINEAR(gen, [](const Wide& w) { return avro::encode_json(w.value, w.s).has_value(); }, linearity::Options{.n = 256, .max_n = 1 << 17});
    // by hand: the fields in the schema's order, whatever the members' (0, 1, ..., 39 as zig-zag varints)
    auto w = gen(40);
    auto e = avro::encode_json(w.value, w.s);
    ASSERT_TRUE(e) << e.error().message();
    sgcl::vector<std::byte> want;
    for (int i = 0; i < 40; ++i) {
        put_varint(want, i);
    }
    EXPECT_EQ(to_hex(*e), to_hex(want));
}

namespace {
    struct only_a {
        int32_t a = 0;
        void describe(sgcl::field_list& f) {
            f.add("a", a);
        }
    };

    // Records D0 ... D(levels - 1), each of two fields of the next with the
    // default {}, the last of an int with the default 1: D0's default holds
    // 2^levels ints from a text of about 120 bytes a level
    std::string doubling(size_t levels) {
        std::string s = R"({"type":"record","name":"Top","fields":[{"name":"a","type":"int"},{"name":"d","type":)";
        for (size_t i = 0; i < levels; ++i) {
            s += R"({"type":"record","name":"D)" + std::to_string(i) + R"(","fields":[{"name":"x","default":{},"type":)";
        }
        s += R"({"type":"record","name":"Leaf","fields":[{"name":"v","type":"int","default":1}]})";
        for (size_t i = levels; i-- > 0;) {
            s += R"(},{"name":"y","default":{},"type":")" + (i + 1 < levels ? "D" + std::to_string(i + 1) : std::string("Leaf")) + R"("}]})";
        }
        return s + R"(,"default":{}}]})";
    }
}

// A field's default is encoded once, when its schema is parsed (each use
// copies its bytes; it was parsed and encoded at every datum): a default
// made of other fields' defaults takes theirs, encoded first; one that
// holds itself (it would never end) is a mismatch where it is used (on
// 804913414 encode_json of it did not end in 30 s); defaults doubling at
// every level are refused past 16 bytes a byte of the schema's text (on
// 804913414 accepted: 20 levels, 2443 bytes of text, made each datum 1 MB
// in 0.3 s, 40 levels 2^40 values)
TEST(Avro, DefaultsEncodedOnceWhenTheSchemaIsParsed) {
    // holds itself: x's default {} is an R, whose x is its default...
    auto self = schema(R"({"type":"record","name":"R","fields":[{"name":"x","type":["R","null"],"default":{}}]})");
    auto e = avro::encode_json(json::parse(sgcl::string("{}")).value(), self);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), errc::type_mismatch);
    EXPECT_NE(std::string(e.error().message().as_string_view()).find("a default that holds itself"), std::string::npos) << e.error().message();
    auto none = schema(R"({"type":"record","name":"R","fields":[]})");
    auto r = avro::decode_json(sgcl::vector<std::byte>(), none, self);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::type_mismatch);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("the default of x: a default that holds itself"), std::string::npos) << r.error().message();
    EXPECT_FALSE(avro::can_read(self, none));
    EXPECT_TRUE(avro::encode_json(json::parse(sgcl::string(R"({"x":null})")).value(), self));   // a value given: the default unused
    // doubling: 4 levels hold 16 ints, each 1 (02); 40 levels refused
    auto top = schema(doubling(4).c_str());
    auto d = avro::encode_json(json::parse(sgcl::string(R"({"a":5})")).value(), top);
    ASSERT_TRUE(d) << d.error().message();
    std::string sixteen = "0a";   // a: 5, then the 16 ints of d: 1 each
    for (int i = 0; i < 16; ++i) {
        sixteen += "02";
    }
    EXPECT_EQ(to_hex(*d), sixteen);
    only_a v;
    v.a = 5;
    EXPECT_EQ(to_hex(avro::encode(v, top)), to_hex(*d));   // a typed value without the field: the same default
    auto read = avro::decode_json(sgcl::vector<std::byte>{std::byte(0x0a)}, schema(R"({"type":"record","name":"Top","fields":[{"name":"a","type":"int"}]})"), top);
    ASSERT_TRUE(read) << read.error().message();
    EXPECT_EQ(std::string((*read)["d"]["x"]["y"]["x"]["y"].to_string().as_string_view()), R"({"v":1})");
    auto huge = avro_schema::parse(sgcl::string(doubling(40)));
    ASSERT_FALSE(huge);
    EXPECT_EQ(huge.error().code(), errc::limit_exceeded);
    // the plain form of a default: a union's value of its first branch the value's kind matches
    auto u = schema(R"({"type":"record","name":"U","fields":[{"name":"a","type":"int"},{"name":"m","type":["null",{"type":"map","values":"long"}],"default":{"k":5}}]})");
    auto um = avro::decode_json(sgcl::vector<std::byte>{std::byte(0x0a)}, schema(R"({"type":"record","name":"U","fields":[{"name":"a","type":"int"}]})"), u);
    ASSERT_TRUE(um) << um.error().message();
    EXPECT_EQ(std::string(um->to_string().as_string_view()), R"({"a":5,"m":{"map":{"k":5}}})");
}

namespace {
    // {"<n-byte key>": [0 x n]} of a map of arrays of ints (the re-check's C1)
    struct KeyedItems {
        avro_schema s;
        json value;
    };

    KeyedItems keyed_items(size_t n) {
        std::string v = "{\"" + std::string(n, 'k') + "\":[";
        for (size_t i = 0; i < n; ++i) {
            v += i ? ",0" : "0";
        }
        return {avro_schema(sgcl::string(R"({"type":"map","values":{"type":"array","items":"int"}})")), json::parse(sgcl::string(v + "]}")).value()};
    }

    struct keyed_holder {
        std::map<std::string, std::vector<int32_t>> m;
        void describe(sgcl::field_list& f) {
            f.add("m", m);
        }
    };
}

// encode_json's frames named their place by a copy of the path: an
// array's n items under a key of n bytes held n copies of it at once (n^2
// bytes from 3n of JSON). Now a frame a level, its place a view of the key
// or its index, the path made only for an error. On de12e52f8: ratio 12.72
// (n 8192 to 4n); now 3.99 (n 16384). The path an error names is the same
TEST(Avro, ItemsUnderALongKeyEncodedFromJsonInLinearTime) {
    EXPECT_LINEAR(keyed_items, [](const KeyedItems& k) { return avro::encode_json(k.value, k.s).has_value(); },
                  linearity::Options{.n = 256, .max_n = 1 << 16});
    // by hand: {"ab": [1, 2]} is a block of 1 entry, the key 04 61 62, a block of 2 ints 02 04, their end, the map's end
    auto s = avro_schema(sgcl::string(R"({"type":"map","values":{"type":"array","items":"int"}})"));
    auto e = avro::encode_json(json::parse(sgcl::string(R"({"ab":[1,2]})")).value(), s);
    ASSERT_TRUE(e) << e.error().message();
    EXPECT_EQ(to_hex(*e), "020461620402040000");
    auto bad = avro::encode_json(json::parse(sgcl::string(R"({"ab":[1,"x"]})")).value(), s);
    ASSERT_FALSE(bad);
    EXPECT_EQ(std::string(bad.error().path().as_string_view()), "/ab/1");
    auto rec = schema(R"({"type":"record","name":"R","fields":[{"name":"a","type":{"type":"array","items":["null",{"type":"record","name":"In","fields":[{"name":"z","type":"int"}]}]}}]})");
    auto deep = avro::encode_json(json::parse(sgcl::string(R"({"a":[null,{"In":{"z":"no"}}]})")).value(), rec);
    ASSERT_FALSE(deep);
    EXPECT_EQ(std::string(deep.error().path().as_string_view()), "/a/1/z");   // a union's value at the union's place
    auto missing = avro::encode_json(json::parse(sgcl::string(R"({"a":[{"In":{}}]})")).value(), rec);
    ASSERT_FALSE(missing);
    EXPECT_EQ(std::string(missing.error().path().as_string_view()), "/a/0/z");
}

// The same frames' memory: a level's, not an item's. Measured (Debug, the
// final code) a peak of 8.9 and 8.9 allocated a unit (a key byte and an item:
// the output's byte, a level's frame); the bounds about 20 % above. On
// de12e52f8 the copies of the key grew with n^2: x15.42 at 4n, 25865 bytes a unit
TEST(Avro, ItemsUnderALongKeyEncodedFromJsonMemory) {
    EXPECT_MEMORY_LINEAR(keyed_items, [](const KeyedItems& k) { return avro::encode_json(k.value, k.s).has_value(); },
                         memory_linearity::Options{.n = 4096, .peak_per_unit = 11, .allocated_per_unit = 11});
}

// The typed encoder made a value's path as a string, an element's from its
// parent's: n items under a key of n bytes were n^2 bytes copied. Now a link
// a level on the stack, the path made only for an error. On de12e52f8:
// ratio 14.15 (n 8192); now 4.00 (n 65536)
TEST(Avro, ItemsUnderALongKeyEncodedTypedInLinearTime) {
    avro_schema s(sgcl::string(R"({"type":"record","name":"H","fields":[{"name":"m","type":{"type":"map","values":{"type":"array","items":"int"}}}]})"));
    auto gen = [](size_t n) {
        keyed_holder h;
        h.m[std::string(n, 'k')] = std::vector<int32_t>(n, 0);
        return h;
    };
    EXPECT_LINEAR(gen, [&](const keyed_holder& h) { return avro::encode(h, s).size(); }, linearity::Options{.n = 256, .max_n = 1 << 18});
    // the path an error names: the field, the key, the index
    avro_schema strings(sgcl::string(R"({"type":"record","name":"H","fields":[{"name":"m","type":{"type":"map","values":{"type":"array","items":"string"}}}]})"));
    keyed_holder h;
    h.m["ab"] = {1, 2};
    try {
        (void)avro::encode(h, strings);
        ADD_FAILURE() << "no mismatch";
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("avro::encode: /m/ab/0: "), std::string::npos) << e.what();
    }
}

// Two writer's fields read into one reader's field (x by its name, y by
// x's alias y): both values went into x's place, so the resolved datum was
// one value too long and the next field read the stray one ({"x":1,"z":2}
// where z's default is 7), or it was dropped unseen; can_read said yes.
// fastavro refuses both. Now the pair is refused where it is made, for
// can_read and decoding alike
TEST(Avro, TwoWriterFieldsIntoOneReaderFieldRefused) {
    auto w = schema(R"({"type":"record","name":"R","fields":[{"name":"x","type":"int"},{"name":"y","type":"int"}]})");
    auto r = schema(R"({"type":"record","name":"R","fields":[{"name":"x","type":"int","aliases":["y"]},{"name":"z","type":"int","default":7}]})");
    auto bytes = avro::encode_json(json::parse(sgcl::string(R"({"x":1,"y":2})")).value(), w).value();
    auto no = avro::can_read(r, w);
    ASSERT_FALSE(no);
    EXPECT_EQ(std::string(no.error().as_string_view()), "the writer's fields x and y are both read as the reader's field x of R");
    auto read = avro::decode_json(bytes, w, r);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code(), errc::type_mismatch);
    auto without_z = schema(R"({"type":"record","name":"R","fields":[{"name":"x","type":"int","aliases":["y"]}]})");
    EXPECT_FALSE(avro::can_read(without_z, w));
    EXPECT_FALSE(avro::decode_json(bytes, w, without_z));
    // one writer field claimed by the reader's name and another reader field's alias: as before, the first (x)
    auto other = schema(R"({"type":"record","name":"R","fields":[{"name":"x","type":"int"},{"name":"v","type":"int","aliases":["y"]}]})");
    auto fine = avro::decode_json(bytes, w, other);
    ASSERT_TRUE(fine) << fine.error().message();
    EXPECT_EQ(std::string(fine->to_string().as_string_view()), R"({"x":1,"v":2})");
}

namespace {
    struct no_fields {
        void describe(sgcl::field_list&) {}
    };

    struct no_fields_rows {
        sgcl::vector<no_fields> v;
        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    // A record of v: an array of n records of n fields of the type null: its
    // datum n (zig-zag) then the end, 2 or 3 bytes; n^2 values walked
    SchemaPair nulls_records(size_t n) {
        std::string s = R"({"type":"record","name":"Top","fields":[{"name":"v","type":{"type":"array","items":{"type":"record","name":"N","fields":[)";
        for (size_t i = 0; i < n; ++i) {
            s += std::string(i ? "," : "") + R"({"name":"f)" + std::to_string(i) + R"(","type":"null"})";
        }
        SchemaPair p{schema((s + "]}}}]}").c_str()), avro_schema(), {}};
        put_varint(p.datum, int64_t(n));
        p.datum.push_back(std::byte(0));
        return p;
    }
}

// Items of no bytes were held to 1024 and one each 8 bytes of the datum,
// whatever each walks: 1024 records of 40 000 nulls from 3 bytes walked
// 4*10^7 values (2.35 s, 400 MB of json). Now the values a datum walks are
// held to 1024, its schema's walk and 16 a byte: an array of records of
// nulls is refused once past it. On de12e52f8: ratio 16.48 (n 256, n records of
// n nulls); now 1.00 (n 256: refused past the bound)
TEST(Avro, RecordsOfFieldsOfNoBytesBoundedByTheirWalk) {
    EXPECT_LINEAR(nulls_records, [](const SchemaPair& p) { return avro::decode_json(p.datum, p.writer).has_value(); },
                  linearity::Options{.n = 64, .max_n = 1024});
    auto many = nulls_records(512);
    auto refused = avro::decode_json(many.datum, many.writer);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), errc::limit_exceeded);
    auto typed = avro::decode<no_fields_rows>(many.datum, many.writer);
    ASSERT_FALSE(typed);
    EXPECT_EQ(typed.error().code(), errc::limit_exceeded);
    auto thirty = nulls_records(30);
    auto rows = avro::decode<no_fields_rows>(thirty.datum, thirty.writer);
    ASSERT_TRUE(rows) << rows.error().message();
    EXPECT_EQ(rows->v.size(), 30u);
    // within: 30 records of 30 nulls (932 values) from 2 bytes; the walk of
    // one record (31) is the schema's own (a record of 2000 nulls is read)
    auto few = nulls_records(30);
    auto j = avro::decode_json(few.datum, few.writer);
    ASSERT_TRUE(j) << j.error().message();
    EXPECT_EQ((*j)["v"].size(), 30u);
    std::string wide = R"({"type":"record","name":"W","fields":[)";
    for (int i = 0; i < 2000; ++i) {
        wide += std::string(i ? "," : "") + R"({"name":"f)" + std::to_string(i) + R"(","type":"null"})";
    }
    auto one = avro::decode_json(sgcl::vector<std::byte>(), schema((wide + "]}").c_str()));
    ASSERT_TRUE(one) << one.error().message();
    EXPECT_EQ(one->size(), 2000u);
}

namespace {
    // The walk bound of a datum (avro.cpp, Budget): values walked at most
    // 1024 + free + 16 a byte of the data, free = min(the root's walk, 1024 +
    // 16 a byte of the schema's text); charged: the root's walk, each block's
    // count times its item's walk, each union value its branch's walk
    bool within(uint64_t charged, uint64_t root_walk, size_t text, size_t bytes) {
        uint64_t free = std::min<uint64_t>(root_walk, 1024 + 16 * uint64_t(text));
        return charged <= 1024 + free + 16 * uint64_t(bytes);
    }

    // n fields f0..f(n-1) of a type
    std::string fields_of(size_t n, const std::string& type, size_t from = 0) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += std::string(i || from ? "," : "") + R"({"name":"f)" + std::to_string(i + from) + R"(","type":)" + type + "}";
        }
        return s;
    }

    // Reused named types: R0 {a: null}, R_k {a: R_(k-1) defined inline, b: "R_(k-1)"}:
    // walk(R_k) = 1 + 2 walk(R_(k-1)), 3 * 2^k - 1, from about 88 bytes of text a level
    std::string reused(size_t k) {
        std::string s = R"({"type":"record","name":"R0","fields":[{"name":"a","type":"null"}]})";
        for (size_t i = 1; i <= k; ++i) {
            s = R"({"type":"record","name":"R)" + std::to_string(i) + R"(","fields":[{"name":"a","type":)" + s + R"(},{"name":"b","type":"R)" +
                std::to_string(i - 1) + R"("}]})";
        }
        return s;
    }

    // A datum's outcome: read (true), refused past the bound (false); any other error fails the test
    bool read_within(const sgcl::expected<json, error>& r) {
        if (!r) {
            EXPECT_EQ(r.error().code(), errc::limit_exceeded) << r.error().message();
        }
        return r.has_value();
    }

    struct skip_all {
        void describe(sgcl::field_list&) {}
    };
}

// Re-check 2 R2-C1: a schema of named types each used twice a level walks
// 3 * 2^k - 1 values a datum from about 88 k bytes of text, and the root's
// walk was free: a datum of 0 bytes walked 2^k values (k 22: 1.2 s, 1.5 GB of
// json; k 40 never ends). Now the root's walk is charged in full, only its
// part up to 1024 + 16 a byte of the text free: a datum of no bytes is read
// while 3 * 2^k - 1 <= 2048 + 16 * text, refused past it (by hand, each k).
// On e926f51fe k 13 (24 575 values, 1192 bytes of text) was read
TEST(Avro, WalkOfReusedNamedTypesBoundedByTheText) {
    for (size_t k = 1; k <= 30; ++k) {
        auto s = schema(reused(k).c_str());
        const uint64_t walk = 3 * (uint64_t(1) << k) - 1;
        const bool expected = within(walk, walk, reused(k).size(), 0);
        auto r = avro::decode<skip_all>(sgcl::vector<std::byte>(), s);
        if (!r) {
            EXPECT_EQ(r.error().code(), errc::limit_exceeded) << r.error().message();
        }
        ASSERT_EQ(r.has_value(), expected) << "k " << k << ", walk " << walk << ", text " << reused(k).size();
        if (k <= 10) {
            EXPECT_TRUE(avro::decode_json(sgcl::vector<std::byte>(), s));
        }
    }
    auto deep = schema(reused(40).c_str());
    EXPECT_FALSE(read_within(avro::decode_json(sgcl::vector<std::byte>(), deep)));
    auto typed = avro::decode<skip_all>(sgcl::vector<std::byte>(), deep);
    ASSERT_FALSE(typed);
    EXPECT_EQ(typed.error().code(), errc::limit_exceeded);
    // read through a reader (the writer's datum walked by the resolution): alike
    EXPECT_FALSE(read_within(avro::decode_json(sgcl::vector<std::byte>(), deep, deep)));
    // and as an array's item: the item's walk charged per item, as before
    auto items = schema((R"({"type":"array","items":)" + reused(40) + "}").c_str());
    EXPECT_FALSE(read_within(avro::decode_json(unhex("0200"), items)));
}

namespace {
    // Re-check 2 R2-M1: T1 a record of 10 000 nulls, T_k {x: "T_(k-1)"}, each
    // defined in turn as a field of D (so used after its definition: a round
    // a level when the walk was found by rounds); the root {defs: ["null",
    // D], pad: bytes, a: array of T_chain}
    std::string chain_schema(size_t chain) {
        std::string d = R"({"type":"record","name":"D","fields":[{"name":"t1","type":{"type":"record","name":"T1","fields":[)" + fields_of(10000, R"("null")") + "]}}";
        for (size_t k = 2; k <= chain; ++k) {
            d += R"(,{"name":"t)" + std::to_string(k) + R"(","type":{"type":"record","name":"T)" + std::to_string(k) + R"(","fields":[{"name":"x","type":"T)" +
                 std::to_string(k - 1) + R"("}]}})";
        }
        d += "]}";
        return R"({"type":"record","name":"Top","fields":[{"name":"defs","type":["null",)" + d + R"(]},{"name":"pad","type":"bytes"},{"name":"a","type":{"type":"array","items":"T)" +
               std::to_string(chain) + R"("}}]})";
    }

    // its datum: defs null, a pad of p bytes, m items (no bytes each)
    sgcl::vector<std::byte> chain_datum(size_t p, size_t m) {
        sgcl::vector<std::byte> d;
        d.push_back(std::byte(0));
        put_varint(d, int64_t(p));
        for (size_t i = 0; i < p; ++i) d.push_back(std::byte(0x55));
        if (m) {
            put_varint(d, int64_t(m));
        }
        d.push_back(std::byte(0));
        return d;
    }

    struct chain_top {
        sgcl::vector<std::byte> pad;
        void describe(sgcl::field_list& f) {
            f.add("pad", pad);
        }
    };
}

// The walk of a type used more than 64 levels after it is defined was short
// (64 rounds settled 64 levels): T_120's 1 + 10 000 + 119 = 10 120 values
// counted as 120, so with avro_options::max_depth raised to 200 a datum of
// 64 KB walked about 1235 values a byte. Now one post-order pass gives it
// exactly: m items are read while 4 + 1 + 10 120 m <= 1024 + 4 + 16 * bytes
// (the root's walk 4 free; its union's null 1). On e926f51fe m + 1 was read
TEST(Avro, WalkOfAChainPastSixtyFourLevelsExact) {
    auto s = schema(chain_schema(120).c_str());
    avro_options deep;
    deep.max_depth = 200;
    const size_t pad = 65536;
    size_t m = 0;
    while (5 + 10120 * uint64_t(m + 1) <= 1028 + 16 * uint64_t(chain_datum(pad, m + 1).size())) {
        ++m;
    }
    ASSERT_GT(m, 100u);   // 103 (the datum 65 543 bytes)
    auto at = avro::decode<chain_top>(chain_datum(pad, m), s, sgcl::mapper<chain_top>(), deep);
    ASSERT_TRUE(at) << at.error().message();
    EXPECT_EQ(at->pad.size(), pad);
    auto past = avro::decode<chain_top>(chain_datum(pad, m + 1), s, sgcl::mapper<chain_top>(), deep);
    ASSERT_FALSE(past) << "m + 1 = " << m + 1 << " items read";
    EXPECT_EQ(past.error().code(), errc::limit_exceeded);
    // 50 levels, the default depth: exact as before
    auto fifty = schema(chain_schema(50).c_str());
    size_t m50 = 0;
    while (5 + 10050 * uint64_t(m50 + 1) <= 1028 + 16 * uint64_t(chain_datum(pad, m50 + 1).size())) {
        ++m50;
    }
    EXPECT_TRUE(avro::decode<chain_top>(chain_datum(pad, m50), fifty));
    EXPECT_FALSE(avro::decode<chain_top>(chain_datum(pad, m50 + 1), fifty));
}

// The bound for each shape a schema has, by hand, at its edge: read at the
// last count the bound allows, refused at the next (limit_exceeded). The
// charges are the root's walk, each block's count times its item's walk,
// each union value its branch's walk; the work a byte of input stays at 16
// values past 1024 and the schema's free walk
TEST(Avro, WalkBoundOfEachShape) {
    // nested arrays: [[R x c]], R {i: int, 15 nulls}: walk 17, 1 byte each
    {
        auto s = schema((R"({"type":"array","items":{"type":"array","items":{"type":"record","name":"R","fields":[{"name":"i","type":"int"})" +
                         fields_of(15, R"("null")", 1) + "]}}}").c_str());
        auto datum = [](size_t c) {
            sgcl::vector<std::byte> d;
            put_varint(d, 1);
            put_varint(d, int64_t(c));
            for (size_t i = 0; i < c; ++i) d.push_back(std::byte(0));
            d.push_back(std::byte(0));
            d.push_back(std::byte(0));
            return d;
        };
        size_t edge = 0;   // 1 (root) + 1 (the outer item) + 17 c
        while (within(2 + 17 * uint64_t(edge + 1), 1, s.to_string().size(), datum(edge + 1).size())) ++edge;
        EXPECT_EQ(edge, 1103u);
        EXPECT_TRUE(read_within(avro::decode_json(datum(edge), s)));
        EXPECT_FALSE(read_within(avro::decode_json(datum(edge + 1), s)));
    }
    // a map of records of 20 nulls: a key of no characters (1 byte), the value's walk 21
    {
        auto s = schema((R"({"type":"map","values":{"type":"record","name":"V","fields":[)" + fields_of(20, R"("null")") + "]}}").c_str());
        auto datum = [](size_t c) {
            sgcl::vector<std::byte> d;
            put_varint(d, int64_t(c));
            for (size_t i = 0; i < c; ++i) d.push_back(std::byte(0));
            d.push_back(std::byte(0));
            return d;
        };
        size_t edge = 0;
        while (within(1 + 21 * uint64_t(edge + 1), 1, s.to_string().size(), datum(edge + 1).size())) ++edge;
        EXPECT_EQ(edge, 214u);
        // a map keeps one value a key: the c values under one key ("" each time) are one member
        EXPECT_TRUE(read_within(avro::decode_json(datum(edge), s)));
        EXPECT_FALSE(read_within(avro::decode_json(datum(edge + 1), s)));
    }
    // a union's branch: [null, R of 20 nulls] values of the branch R (1 byte each): 1 + 21 a value
    {
        auto s = schema((R"({"type":"array","items":["null",{"type":"record","name":"U","fields":[)" + fields_of(20, R"("null")") + "]}]}").c_str());
        auto datum = [](size_t c) {
            sgcl::vector<std::byte> d;
            put_varint(d, int64_t(c));
            for (size_t i = 0; i < c; ++i) d.push_back(std::byte(2));
            d.push_back(std::byte(0));
            return d;
        };
        size_t edge = 0;
        while (within(1 + 22 * uint64_t(edge + 1), 1, s.to_string().size(), datum(edge + 1).size())) ++edge;
        EXPECT_EQ(edge, 178u);
        EXPECT_TRUE(read_within(avro::decode_json(datum(edge), s)));
        EXPECT_FALSE(read_within(avro::decode_json(datum(edge + 1), s)));
    }
    // records of empty items: an array of R {30 fields of an empty record E}: no bytes, walk 31 each
    {
        auto s = schema((R"({"type":"array","items":{"type":"record","name":"R","fields":[{"name":"f0","type":{"type":"record","name":"E","fields":[]}})" +
                         fields_of(29, R"("E")", 1) + "]}}").c_str());
        auto datum = [](size_t c) {
            sgcl::vector<std::byte> d;
            put_varint(d, int64_t(c));
            d.push_back(std::byte(0));
            return d;
        };
        size_t edge = 0;
        while (within(1 + 31 * uint64_t(edge + 1), 1, s.to_string().size(), datum(edge + 1).size())) ++edge;
        EXPECT_EQ(edge, 34u);   // 1 + 31 * 34 = 1055 <= 1024 + 1 + 16 * 2
        EXPECT_TRUE(read_within(avro::decode_json(datum(edge), s)));
        EXPECT_FALSE(read_within(avro::decode_json(datum(edge + 1), s)));
    }
    // a recursive named type: N {e: a record of 30 nulls, next: ["null", N]}, d levels from d bytes:
    // the root 33, each next level 33, the last null 1 (max_depth raised: two frames a level)
    {
        auto s = schema((R"({"type":"record","name":"N","fields":[{"name":"e","type":{"type":"record","name":"E30","fields":[)" + fields_of(30, R"("null")") +
                         R"(]}},{"name":"next","type":["null","N"]}]})").c_str());
        auto datum = [](size_t levels) {
            sgcl::vector<std::byte> d;
            for (size_t i = 1; i < levels; ++i) d.push_back(std::byte(2));
            d.push_back(std::byte(0));
            return d;
        };
        avro_options o;
        o.max_depth = 1000;
        size_t edge = 0;
        while (within(33 * uint64_t(edge + 1) + 1, 33, s.to_string().size(), datum(edge + 1).size())) ++edge;
        EXPECT_EQ(edge, 62u);
        EXPECT_TRUE(read_within(avro::decode_json(datum(edge), s, o)));
        EXPECT_FALSE(read_within(avro::decode_json(datum(edge + 1), s, o)));
        // a list of a byte a level more (an int beside): 35 values for 2 bytes, read at any depth the options allow
        auto list = schema(R"({"type":"record","name":"L","fields":[{"name":"v","type":"int"},{"name":"next","type":["null","L"]}]})");
        std::string bytes;
        for (int i = 0; i < 400; ++i) bytes += "0202";
        EXPECT_TRUE(read_within(avro::decode_json(unhex(bytes + "0000"), list, o)));
    }
}
// The sorted indexes of a parsed schema (past 16 symbols, fields or
// aliases) grow with it: per unit, an enum symbol and a record field with
// an alias, about 57 bytes of text, they add 16 bytes (4 the symbol's
// place, 4 the field's, 8 the alias's). The rest is the parse's JSON tree
// and the nodes, which share the tree's strings of the names (DESIGN 919):
// measured (Debug, the final code) a peak of 1227.0 and 1611.2 allocated a
// unit (1322.5 and 1805.1 with the nodes' strings copied, plain); the bounds
// about 20 % above
// (a sort of a copy of every name, an index growing per unit past its
// size, would show above them)
TEST(Avro, SchemaIndexesMemoryPerSymbolAndField) {
    auto gen = [](size_t n) {
        std::string s = R"({"type":"record","name":"R","fields":[)";
        for (size_t i = 0; i < n; ++i) {
            s += R"({"name":"f)" + std::to_string(i) + R"(","aliases":["g)" + std::to_string(i) + R"("],"type":"null"},)";
        }
        s += R"({"name":"e","type":{"type":"enum","name":"E","symbols":[)";
        for (size_t i = 0; i < n; ++i) {
            s += (i ? ",\"s" : "\"s") + std::to_string(i) + "\"";
        }
        return sgcl::string(s + "]}}]}");
    };
    EXPECT_MEMORY_LINEAR(gen, [](const sgcl::string& s) { return avro_schema::parse(s).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 1480, .allocated_per_unit = 1950});
}

// What a parse keeps that grows with a union and with defaults: past 16
// branches the union's two orders (8 bytes a branch), each named type's
// alias in the schema's alias index (8 bytes), each default encoded once
// (here a long of 1 byte, in a string of its own). Per unit, a record
// branch with an alias and a field with a default, about 100 bytes of
// text: measured (Debug, the final code) a peak of 1691.8 and 2260.4 allocated
// (1755.9 and 2574.3 with the graph plain, DESIGN 919); the bounds about 20 %
// above (an index growing per branch past its size,
// a default kept as its text and its encoding, would show above them)
TEST(Avro, UnionIndexAndDefaultsMemoryPerBranch) {
    auto gen = [](size_t n) {
        std::string s = R"({"type":"record","name":"Top","fields":[{"name":"u","type":[)";
        for (size_t i = 0; i < n; ++i) {
            s += std::string(i ? "," : "") + R"({"type":"record","name":"R)" + std::to_string(i) + R"(","aliases":["Old)" + std::to_string(i) +
                 R"("],"fields":[{"name":"v","type":"long","default":7}]})";
        }
        return sgcl::string(s + "]}]}");
    };
    EXPECT_MEMORY_LINEAR(gen, [](const sgcl::string& s) { return avro_schema::parse(s).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 2050, .allocated_per_unit = 2720});
}

// Single object encoding: C3 01, the fingerprint little-endian, the datum
TEST(Avro, SingleObjects) {
    auto s = schema(R"("long")");
    auto datum = encoded(R"("long")", "27");
    auto message = avro::single_object(datum, s);
    ASSERT_EQ(message.size(), 11u);
    EXPECT_EQ(uint8_t(message[0]), 0xC3);
    EXPECT_EQ(uint8_t(message[1]), 0x01);
    auto split = avro::split_single_object(message);
    ASSERT_TRUE(split);
    EXPECT_EQ(split->first, s.fingerprint());
    EXPECT_EQ(to_hex(sgcl::vector<std::byte>(split->second.begin(), split->second.end())), "36");
    EXPECT_FALSE(avro::split_single_object(unhex("c301000000000000")));   // 8 bytes: short
    auto bad = avro::split_single_object(unhex("c30200000000000000003600"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::syntax);
    // the JSON encoding's refusals: the path of the value
    auto rec = schema(R"({"type":"record","name":"R","fields":[{"name":"a","type":{"type":"array","items":"int"}}]})");
    auto e = avro::encode_json(json::parse(sgcl::string(R"({"a":[1,"two"]})")).value(), rec);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), errc::type_mismatch);
    EXPECT_EQ(e.error().path(), "/a/1");
}

// The JSON form's memory grows with the items: an array of n longs is
// n json numbers (24 B each in its buffer, doubling) and the builder's
// vector (24 B, doubling) — about 2 x 24 x 2 a long at most; bound 128
TEST(Avro, MemoryPerItem) {
    auto s = schema(R"({"type":"array","items":"long"})");
    auto gen = [](size_t n) {
        std::string b;
        b += char(uint8_t(n * 2 & 0x7F) | 0x80);
        size_t v = (n * 2) >> 7;
        while (v >= 0x80) {
            b += char(uint8_t(v) | 0x80);
            v >>= 7;
        }
        b += char(v);
        b += std::string(n, '\x02');
        b += '\0';
        return b;
    };
    EXPECT_MEMORY_LINEAR(gen, [&](const std::string& b) {
        return avro::decode_json(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(b.data()), b.size()), s).has_value();
    }, memory_linearity::Options{.n = 4000, .peak_per_unit = 128, .allocated_per_unit = 256});
}

namespace {
    // A type nested n arrays deep (vector<vector<...<int64_t>>>): the typed
    // walk follows the type's operations, one call a level (avro.cpp, top)
    template<int N>
    struct nest {
        using type = sgcl::vector<typename nest<N - 1>::type>;
    };

    template<>
    struct nest<0> {
        using type = int64_t;
    };

    template<int N>
    struct holder {
        typename nest<N>::type v;

        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    template<int N>
    typename nest<N>::type nested_value() {
        if constexpr (N == 0) {
            return 7;
        } else {
            typename nest<N>::type v;
            v.push_back(nested_value<N - 1>());
            return v;
        }
    }
}

// The walks on a 128 KB stack (DESIGN 545/549): the JSON forms and
// resolution by explicit stacks at any depth the options allow (a recursive
// record 100 levels deep under max_depth 512), the typed walk recursing up
// to max_depth (a record of 60 arrays, under its 64)
TEST(Avro, SmallStack) {
    constexpr int Depth = 60;
    std::string s = "\"long\"";
    for (int i = 0; i < Depth; ++i) s = "{\"type\":\"array\",\"items\":" + s + "}";
    s = "{\"type\":\"record\",\"name\":\"H\",\"fields\":[{\"name\":\"v\",\"type\":" + s + "}]}";
    avro_schema arrays = avro_schema::parse(sgcl::string(s)).value();
    auto list = avro_schema::parse(sgcl::string(R"({"type":"record","name":"N","fields":[{"name":"next","type":["null","N"]}]})")).value();
    std::string deep;
    for (int i = 0; i < 100; ++i) deep += "02";
    deep += "00";
    std::atomic<int> ok{0};
    small_stack::on_stack(
        [&] {
            holder<Depth> value;
            value.v = nested_value<Depth>();
            auto bytes = avro::encode(value, arrays);
            auto back = avro::decode<holder<Depth>>(bytes, arrays);
            ok += back.has_value() && avro::encode(*back, arrays) == bytes;
            avro_options deeper;
            deeper.max_depth = 512;
            auto j = avro::decode_json(unhex(deep), list, deeper);
            ok += j.has_value();
            if (j) ok += avro::encode_json(*j, list).has_value();
            // a type wrapped in {"type": ...} 250 times (the JSON's depth
            // limit is 256): unwrapped by a loop. On 804913414 a call a level,
            // 2.1 KB each: past the 128 KB stack
            std::string wrapped = "\"int\"";
            for (int i = 0; i < 250; ++i) wrapped = "{\"type\":" + wrapped + "}";
            auto w = avro_schema::parse(sgcl::string(wrapped));
            ok += w.has_value() && w->canonical() == "\"int\"";
        },
        128 * 1024);
    EXPECT_EQ(ok.load(), 4);
}

namespace {
    // Recursive types whose data chooses the typed walk's depth (review
    // c1-g14 C1): a record holding an array of itself, a record holding a
    // union with itself (a pointer), a record holding a map of itself
    struct tree_node {
        sgcl::vector<tree_node> kids;

        void describe(sgcl::field_list& f) {
            f.add("kids", kids);
        }
    };

    struct list_node {
        sgcl::tracked_ptr<list_node> next;

        void describe(sgcl::field_list& f) {
            f.add("next", next);
        }
    };

    struct map_node {
        sgcl::map<sgcl::string, map_node> m;

        void describe(sgcl::field_list& f) {
            f.add("m", m);
        }
    };

    std::string repeat(std::string_view s, int n) {
        std::string r;
        for (int i = 0; i < n; ++i) r += s;
        return r;
    }
}

// The typed walk of recursive types on a small stack: their data reaches
// the typed walk's limit, 128 levels (avro_options::max_depth held to it, as
// the encoder's), in each costly shape: a record to an array (two levels a
// node), a record to a union to a record (one), a record to a map (two).
// The stack at the limit, painted below the call
// (AvroKeptPlaces.TheWalksStackAtTheirLimit, Release, the final code of
// DESIGN 1521, whose pointer level holds its object and checks its steps):
// decoding 33.5 KB record>array, 40.6 KB record>union>record, 38.1 KB
// record>map; encoding 36.2, 49.8 and 62.4 KB (263, 320, 300 and 285, 392,
// 491 B a level), against 31.4, 18.3, 36.1 and 29.0, 23.2, 58.3 KB on its
// base by the same test. When a field_list of ~2.1 KB stood in each
// record's frame and the scalars in every level's frame, the default max_depth
// of 64 overflowed it at 32 record>array nodes (SIGBUS).
//
// In a build without optimisation a level takes 767, 1025 and 788 B
// decoding, 956, 1184 and 1158 B encoding (the same test on 512 KB, the
// final code), and the net under the walk (avro.cpp, StackNet) keeps
// stack_guard's reserve, 64 KB there: on a thread of 128 KB of its own such
// a build walks one of the four cases at the limit (63 record>array nodes,
// 127 list nodes, 63 map nodes, and 31 record>array nodes under the default
// max_depth) and the net refuses the other three, while the four one level
// past the limit are refused with depth_limit (the AVRO-SMALL line: walked
// 1, netted 3, refused 4). So the exact counts hold on 128 KB in an
// optimized build only (walked 4, netted 0); elsewhere every case at the
// limit is walked or refused by the net, nothing else, and on 512 KB
// (macOS's threads other than the main one; eight times that under a
// sanitizer) every build gives the exact counts.
TEST(Avro, SmallStackRecursiveTypes) {
    auto trees = avro_schema::parse(sgcl::string(R"({"type":"record","name":"T","fields":[{"name":"kids","type":{"type":"array","items":"T"}}]})")).value();
    auto lists = avro_schema::parse(sgcl::string(R"({"type":"record","name":"L","fields":[{"name":"next","type":["null","L"]}]})")).value();
    auto maps = avro_schema::parse(sgcl::string(R"({"type":"record","name":"M","fields":[{"name":"m","type":{"type":"map","values":"M"}}]})")).value();
    // n nodes each with one child: a tree's 02 (one item) n times, then the
    // innermost's empty array and every block's end; a list's 02 (the second
    // branch) n times, then 00 (null); a map's entries keyed "a" (02 02 61)
    auto tree = [](int n) { return unhex(repeat("02", n) + repeat("00", n + 1)); };
    auto list = [](int n) { return unhex(repeat("02", n) + "00"); };
    auto map = [](int n) { return unhex(repeat("020261", n) + repeat("00", n + 1)); };
    avro_options unbounded;
    unbounded.max_depth = size_t(1) << 30;   // held to 128 by the typed walk
    struct Counts {
        std::atomic<int> ok{0};        // decoded, and encoded back to the same bytes
        std::atomic<int> refused{0};   // refused with depth_limit, past a depth
        std::atomic<int> netted{0};    // refused by the net: the decoding with depth_limit, or the encoding
        std::atomic<int> other{0};
    };
    auto walk = [&](Counts& n) {
        auto check_refused = [&](const auto& r) {
            if (!r.has_value() && r.error().code() == errc::depth_limit) {
                ++n.refused;
            } else {
                ++n.other;
            }
        };
        auto check_walked = [&](const auto& r, const sgcl::vector<std::byte>& bytes, const avro_schema& s) {
            if (!r.has_value()) {
                const bool net = r.error().code() == errc::depth_limit && r.error().message().as_string_view().find("thread's stack") != std::string_view::npos;
                ++(net ? n.netted : n.other);
                return;
            }
            try {
                ++(avro::encode(*r, s) == bytes ? n.ok : n.other);
            } catch (const std::invalid_argument& e) {
                ++(std::string_view(e.what()).find("thread's stack") != std::string_view::npos ? n.netted : n.other);
            }
        };
        // the default max_depth (64): 32 tree nodes reach it (the case
        // that overflowed), refused cleanly; 31 decoded
        check_refused(avro::decode<tree_node>(tree(32), trees));
        check_walked(avro::decode<tree_node>(tree(31), trees), tree(31), trees);
        // at the typed walk's limit: 63 tree or map nodes (depth 127),
        // 127 list nodes; one more refused
        check_walked(avro::decode<tree_node>(tree(63), trees, sgcl::mapper<tree_node>(), unbounded), tree(63), trees);
        check_refused(avro::decode<tree_node>(tree(64), trees, sgcl::mapper<tree_node>(), unbounded));
        check_walked(avro::decode<list_node>(list(127), lists, sgcl::mapper<list_node>(), unbounded), list(127), lists);
        check_refused(avro::decode<list_node>(list(128), lists, sgcl::mapper<list_node>(), unbounded));
        check_walked(avro::decode<map_node>(map(63), maps, sgcl::mapper<map_node>(), unbounded), map(63), maps);
        check_refused(avro::decode<map_node>(map(64), maps, sgcl::mapper<map_node>(), unbounded));
    };
    Counts small;
    small_stack::on_stack([&] { walk(small); }, 128 * 1024);
    std::printf("AVRO-SMALL 128 KB walked %d netted %d refused %d\n", small.ok.load(), small.netted.load(), small.refused.load());
#if defined(NDEBUG)
    constexpr bool optimized = small_stack::SanitizerFactor == 1;
#else
    constexpr bool optimized = false;
#endif
    if (optimized) {
        EXPECT_EQ(small.ok.load(), 4);
        EXPECT_EQ(small.netted.load(), 0);
    } else {
        EXPECT_EQ(small.ok.load() + small.netted.load(), 4);
    }
    EXPECT_EQ(small.refused.load(), 4);
    EXPECT_EQ(small.other.load(), 0);
    Counts thread;
    small_stack::on_stack([&] { walk(thread); });   // 512 KB
    EXPECT_EQ(thread.ok.load(), 4);
    EXPECT_EQ(thread.refused.load(), 4);
    EXPECT_EQ(thread.netted.load(), 0);
    EXPECT_EQ(thread.other.load(), 0);
}

namespace {
    // A frame of some 100 to 200 bytes a level, down to where the stack left
    // is under `left`; then f, there, within a level's frame of `left`
    volatile const char* volatile escaped_frame = nullptr;

    SGCL_NOINLINE void at_stack_left(size_t left, const std::function<void()>& f) {
        if (sgcl::detail::stack_left() < left) {
            f();
            return;
        }
        char frame[100];
        std::memset(frame, 1, sizeof frame);
        escaped_frame = frame;   // the frame kept, its size counted
        at_stack_left(left, f);
        escaped_frame = frame;
    }
}

// The net under the typed walk in every build (avro.cpp, StackNet; DESIGN
// 933, 1113): on a 128 KB stack (eight times that under a sanitizer), the
// walk is placed above stack_guard's reserve by twice the least margin at
// which a datum four nodes deep, whose last two levels the net asks about,
// decodes and encodes; there the walk at its limit (63 nodes) is refused
// with depth_limit and the net's message, the encoding of such a value
// throws std::invalid_argument with it, and four nodes still pass. The
// margin is measured, never a share of the reserve: a level's frame does
// not grow with the reserve. Under the undefined-behaviour sanitizer,
// optimized, the reserve is 256 KB and a quarter of it, the margin this
// test left until DESIGN 1113, is 64 KB, while 63 nodes decoded in 34.5 KB
// from the call, their deepest ask 29.4 KB above the floor, and passed
// (measured on fc7552a5b). Four nodes go 9 levels deep, 63 nodes 127, and
// the walk's own frames above its first level are a few KB: twice the
// least margin lies between (the test prints it). Before DESIGN 933 the
// walk at its limit ran off the end of the stack (SIGBUS); a net that
// never asks lets it decode
TEST(Avro, SmallStackNetRefusesBeforeTheEnd) {
    auto trees = avro_schema::parse(sgcl::string(R"({"type":"record","name":"T","fields":[{"name":"kids","type":{"type":"array","items":"T"}}]})")).value();
    auto tree = [](int n) { return unhex(repeat("02", n) + repeat("00", n + 1)); };
    avro_options unbounded;
    unbounded.max_depth = size_t(1) << 30;
    const sgcl::vector<std::byte> deep = tree(63);
    const sgcl::vector<std::byte> shallow = tree(4);
    std::atomic<int> done{0};
    small_stack::on_stack(
        [&] {
            tree_node value;   // 63 nodes deep, made by a loop
            for (int i = 0; i < 63; ++i) {
                tree_node up;
                up.kids.push_back(std::move(value));
                value = std::move(up);
            }
            // the least margin above the reserve, in steps of 256 B, at which
            // four nodes decode and encode; within a quarter of the reserve (8 KB
            // optimized without a sanitizer, 16 KB with assertions, 64 KB under a
            // sanitizer): the net stops no walk the stack still holds
            size_t least = 0;
            for (size_t m = 256; m <= sgcl::detail::StackReserve / 4 && least == 0; m += 256) {
                at_stack_left(sgcl::detail::StackReserve + m, [&] {
                    auto s = avro::decode<tree_node>(shallow, trees, sgcl::mapper<tree_node>(), unbounded);
                    if (s.has_value()) {
                        try {
                            if (avro::encode(*s, trees) == shallow) {
                                least = m;
                            }
                        } catch (const std::invalid_argument&) {
                        }
                    }
                });
            }
            ASSERT_NE(least, 0u);
            std::printf("avro net: four nodes pass %zu B above the reserve of %zu B; 63 nodes placed %zu B above it\n", least, sgcl::detail::StackReserve, 2 * least);
            at_stack_left(sgcl::detail::StackReserve + 2 * least, [&] {
                auto r = avro::decode<tree_node>(deep, trees, sgcl::mapper<tree_node>(), unbounded);
                ASSERT_FALSE(r.has_value());
                EXPECT_EQ(r.error().code(), errc::depth_limit);
                EXPECT_NE(r.error().message().as_string_view().find("values nested past what the thread's stack holds"), std::string_view::npos);
                try {
                    (void)avro::encode(value, trees);
                    ADD_FAILURE() << "the encoding of 63 nodes went past the net";
                } catch (const std::invalid_argument& e) {
                    EXPECT_NE(std::string_view(e.what()).find("values nested past what the thread's stack holds"), std::string_view::npos) << e.what();
                }
                auto s = avro::decode<tree_node>(shallow, trees, sgcl::mapper<tree_node>(), unbounded);
                ASSERT_TRUE(s.has_value());
                EXPECT_EQ(avro::encode(*s, trees), shallow);
                ++done;
            });
        },
        128 * 1024);
    EXPECT_EQ(done.load(), 1);
}

namespace {
    // A schema of n records, each with an alias, a long, a string with a
    // default, an enum, an array and a union with a default
    sgcl::string records_schema(size_t n) {
        std::string t = R"({"type":"record","name":"Root","namespace":"com.example","fields":[)";
        for (size_t r = 0; r < n; ++r) {
            const std::string k = std::to_string(r);
            t += (r ? "," : "") + std::string(R"({"name":"f)") + k + R"(","type":{"type":"record","name":"R)" + k + R"(","aliases":["Old)" + k +
                 R"("],"fields":[{"name":"id","type":"long"},{"name":"name","type":"string","default":"x"},{"name":"kind","type":{"type":"enum","name":"K)" + k +
                 R"(","symbols":["A","B","C"]}},{"name":"tags","type":{"type":"array","items":"string"}},{"name":"opt","type":["null","double"],"default":null}]}})";
        }
        return sgcl::string(t + "]}");
    }

    struct Planned {
        int64_t a = 0;
        sgcl::string b;
        int32_t c = 0;
        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("b", b);
            f.add("c", c);
        }
    };
}

// A schema keeps its graph in managed memory, as its state (DESIGN 919): its
// nodes, names, fields, symbols, its text and canonical form, so that a
// schema let go of keeps nothing the collector's trigger does not count. On
// 89c774d75 they were plain: 68 976 B a schema of 20 records (6 948
// bytes of text)
TEST(Avro, ASchemaKeepsItsGraphInManagedMemory) {
    const sgcl::string text = records_schema(20);
    EXPECT_LT(plain_bytes_per_object("avro_schema of 20 records", 50, [&](size_t) { return avro_schema::parse(text).value(); }), 256.0);
}

// A resolution's plan, kept for a container's records, keeps its pairs and
// their lists in managed memory (DESIGN 919). On 89c774d75 they were plain:
// 736 B a plan of one record read through a reader's schema
TEST(Avro, AResolutionPlanKeepsItsListsInManagedMemory) {
    const avro_schema writer = schema(R"({"type":"record","name":"P","fields":[{"name":"a","type":"long"},{"name":"b","type":"string"}]})");
    const avro_schema reader = schema(R"({"type":"record","name":"P","fields":[{"name":"b","type":"string"},{"name":"a","type":"long"},{"name":"c","type":"int","default":3}]})");
    const Planned v{7, sgcl::string("seven"), 0};
    const sgcl::vector<std::byte> datum = avro::encode(v, writer);
    const sgcl::mapper<Planned> m;
    const avro_options o;
    auto plan_of = [&](size_t) {
        auto plan = sgcl::encoding::detail::avro_plan(writer, reader);
        Planned got;
        auto n = sgcl::encoding::detail::avro_decode_prefix(std::addressof(got), sgcl::detail::value_ops<Planned>(), sgcl::detail::MapperAccess::call(m), datum, writer, &reader, o,
                                            plan.get());
        EXPECT_TRUE(n && got.a == 7 && got.c == 3);
        return plan;
    };
    EXPECT_LT(plain_bytes_per_object("avro resolution plan", 200, plan_of), 64.0);
}

// An enumeration without names (DESIGN 1565, round 4, point 7): its schema
// follows its underlying type, "int" for 8 and 16 bits and a signed 32-bit
// one, "long" for an unsigned 32-bit one and both 64-bit ones; encode writes
// the value as it is, an unsigned 64-bit one's of 2^63 or more refused
// (std::invalid_argument, never written negative); decode of a negative long
// into an unsigned enum refuses (out_of_range). Bytes written before under
// "int" (the same zigzag varint) read back under the new schema, alone and
// through the resolution's int to long
namespace {
    enum class ae_u8 : uint8_t {};
    enum class ae_i8 : int8_t {};
    enum class ae_u16 : uint16_t {};
    enum class ae_i16 : int16_t {};
    enum class ae_u32 : uint32_t {};
    enum class ae_i32 : int32_t {};
    enum class ae_u64 : uint64_t {};
    enum class ae_i64 : int64_t {};

    template<class E>
    struct ae_box {
        E e{};

        void describe(sgcl::field_list& f) {
            f.add("e", e);
        }
    };

    template<class E>
    std::string ae_schema_type() {
        const std::string s(avro_schema::of<ae_box<E>>().to_string().as_string_view());
        const size_t at = s.find("\"type\":\"", s.find("\"fields\""));
        return at == std::string::npos ? s : s.substr(at + 8, s.find('"', at + 8) - at - 8);
    }

    // each extreme of the type written and read back to itself
    template<class E>
    void ae_round(const char* name) {
        using I = std::underlying_type_t<E>;
        const avro_schema s = avro_schema::of<ae_box<E>>();
        for (I v : {std::numeric_limits<I>::min(), std::numeric_limits<I>::max(), I(0), I(1)}) {
            if constexpr (std::is_same_v<I, uint64_t>) {
                if (v > uint64_t(INT64_MAX)) {
                    continue;   // refused below
                }
            }
            ae_box<E> x;
            x.e = E(v);
            const sgcl::vector<sgcl::byte> b = avro::encode(x, s);
            auto back = avro::decode<ae_box<E>>(b, s);
            ASSERT_TRUE(back.has_value()) << name << ": " << back.error().message();
            EXPECT_EQ(I(back->e), v) << name;
        }
    }
}

TEST(Avro, AnEnumWithoutNamesHasTheSchemaOfItsType) {
    EXPECT_EQ(ae_schema_type<ae_u8>(), "int");
    EXPECT_EQ(ae_schema_type<ae_i8>(), "int");
    EXPECT_EQ(ae_schema_type<ae_u16>(), "int");
    EXPECT_EQ(ae_schema_type<ae_i16>(), "int");
    EXPECT_EQ(ae_schema_type<ae_i32>(), "int");
    EXPECT_EQ(ae_schema_type<ae_u32>(), "long");
    EXPECT_EQ(ae_schema_type<ae_i64>(), "long");
    EXPECT_EQ(ae_schema_type<ae_u64>(), "long");
    ae_round<ae_u8>("uint8");
    ae_round<ae_i8>("int8");
    ae_round<ae_u16>("uint16");
    ae_round<ae_i16>("int16");
    ae_round<ae_u32>("uint32");
    ae_round<ae_i32>("int32");
    ae_round<ae_u64>("uint64");
    ae_round<ae_i64>("int64");
}

TEST(Avro, AnUnsignedEnumPastALongIsRefused) {
    for (uint64_t v : {uint64_t(1) << 63, UINT64_MAX}) {
        ae_box<ae_u64> x;
        x.e = ae_u64(v);
        EXPECT_THROW((void)avro::encode(x, avro_schema::of<ae_box<ae_u64>>()), std::invalid_argument) << v;
    }
    // a negative long (zigzag 1: -1) into an unsigned enum
    const std::vector<sgcl::byte> minus_one{sgcl::byte(0x01)};
    auto r = avro::decode<ae_box<ae_u64>>(sgcl::span<const sgcl::byte>(minus_one.data(), minus_one.size()), avro_schema::of<ae_box<ae_u64>>());
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), errc::out_of_range);
    auto r32 = avro::decode<ae_box<ae_u32>>(sgcl::span<const sgcl::byte>(minus_one.data(), minus_one.size()), avro_schema::of<ae_box<ae_u32>>());
    ASSERT_FALSE(r32.has_value());
    EXPECT_EQ(r32.error().code(), errc::out_of_range);
}

// What the code before wrote for an int64 or a uint32 enum, under the schema
// "int": 5 as the zigzag varint 0a, 7 as 0e. Read under the new schema
// ("long", the same varint) and through the resolution from the old schema
TEST(Avro, AnEnumWrittenUnderIntReadsBackUnderLong) {
    const avro_schema old_int(sgcl::string(R"({"type":"record","name":"ae_box","fields":[{"name":"e","type":"int"}]})"));
    const avro_schema new_long(sgcl::string(R"({"type":"record","name":"ae_box","fields":[{"name":"e","type":"long"}]})"));
    const std::vector<sgcl::byte> five{sgcl::byte(0x0a)};
    const std::vector<sgcl::byte> seven{sgcl::byte(0x0e)};
    const sgcl::span<const sgcl::byte> b5(five.data(), five.size());
    const sgcl::span<const sgcl::byte> b7(seven.data(), seven.size());
    auto a = avro::decode<ae_box<ae_i64>>(b5, new_long);
    ASSERT_TRUE(a.has_value()) << a.error().message();
    EXPECT_EQ(int64_t(a->e), 5);
    auto b = avro::decode<ae_box<ae_i64>>(b5, old_int, new_long);
    ASSERT_TRUE(b.has_value()) << b.error().message();
    EXPECT_EQ(int64_t(b->e), 5);
    auto c = avro::decode<ae_box<ae_u32>>(b7, old_int, new_long);
    ASSERT_TRUE(c.has_value()) << c.error().message();
    EXPECT_EQ(uint32_t(c->e), 7u);
    auto d = avro::decode<ae_box<ae_u32>>(b7, avro_schema::of<ae_box<ae_u32>>());
    ASSERT_TRUE(d.has_value()) << d.error().message();
    EXPECT_EQ(uint32_t(d->e), 7u);
}
