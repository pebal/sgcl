//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding: the family of documents and its provider (DESIGN 785, 857;
// MIXINS.md §5, §9): the contract of encoding::family::document (implying
// sgcl::family::text) on a document of the test's own, and value_kind() of
// every kind of every member — json, toml, yaml, cbor (and MessagePack's
// extension, a cbor), plist. The mapping is DESIGN 785's: each format's
// kinds onto null, boolean, number, string, bytes, array, map and other.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/encoding/document_rows.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/yaml.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

using namespace sgcl;
using encoding::cbor;
using encoding::json;
using encoding::plist;
using encoding::toml;
using encoding::yaml;
using encoding::value_kind;
namespace ef = sgcl::encoding::family;
using sgcl::req::declares;

namespace {
    // A flat document of the program's: every value a string; it declares
    // the family and gives the contract alone
    class MinDocument {
    public:
        using families = sgcl::families<ef::document>;

        MinDocument() = default;
        explicit MinDocument(string text) : _text(std::move(text)), _kind(value_kind::string) {}

        encoding::value_kind value_kind() const noexcept { return _kind; }
        string as_string() const noexcept { return _text; }
        size_t size() const noexcept { return 0; }
        MinDocument operator[](const string&) const noexcept { return {}; }
        MinDocument operator[](size_t) const noexcept { return {}; }
        bool contains(const string&) const noexcept { return false; }
        slice<const MinDocument> elements() const noexcept { return {}; }

    private:
        string _text;
        encoding::value_kind _kind = encoding::value_kind::null;
    };

    // The same methods, no line: membership is nominal
    struct LookAlikeDocument {
        encoding::value_kind value_kind() const noexcept;
        string as_string() const;
        size_t size() const noexcept;
        LookAlikeDocument operator[](const string&) const noexcept;
        LookAlikeDocument operator[](size_t) const noexcept;
        bool contains(const string&) const noexcept;
        slice<const LookAlikeDocument> elements() const noexcept;
    };

    // The line without the contract (an optional text, no kind)
    struct NoKind {
        using families = sgcl::families<ef::document>;
        optional<string> as_string() const noexcept;
        size_t size() const noexcept;
    };

    // A program's document with the conversions: it derives the provider
    class ProvidedDocument
    : public encoding::mixin::document_ops<ProvidedDocument> {
    public:
        using families = sgcl::families<ef::document>;

        ProvidedDocument() = default;
        explicit ProvidedDocument(string text) : _text(std::move(text)), _kind(value_kind::string) {}
        ProvidedDocument(encoding::value_kind k, string text) : _text(std::move(text)), _kind(k) {}

        encoding::value_kind value_kind() const noexcept { return _kind; }
        string as_string() const noexcept { return _text; }
        size_t size() const noexcept { return 0; }
        ProvidedDocument operator[](const string&) const noexcept { return {}; }
        ProvidedDocument operator[](size_t) const noexcept { return {}; }
        bool contains(const string&) const noexcept { return false; }
        slice<const ProvidedDocument> elements() const noexcept { return {}; }

    private:
        string _text;
        encoding::value_kind _kind = encoding::value_kind::null;
    };

    // The line and a text, but no elements: refused too
    struct TextOnly {
        using families = sgcl::families<ef::document>;
        encoding::value_kind value_kind() const noexcept;
        string as_string() const;
    };
}

// --- the contract, both ways ---

static_assert(ef::document::contract<MinDocument> && ef::document::contract<LookAlikeDocument>);
static_assert(declares<MinDocument, ef::document> && declares<const MinDocument&, ef::document>);
// document implies text: a document is text by its as_string(), and no
// bytes (a text built per call has no as_span())
static_assert(declares<MinDocument, sgcl::family::text> && !declares<MinDocument, sgcl::family::bytes>);
static_assert(!declares<LookAlikeDocument, ef::document> && !declares<LookAlikeDocument, sgcl::family::text>);
static_assert(!declares<NoKind, ef::document> && !declares<TextOnly, ef::document> && !declares<int, ef::document>
              && !declares<string, ef::document>);
// no other family of encoding implies text
static_assert(!declares<encoding::base64, sgcl::family::text>);

// --- value_kind(), every kind of every member ---

TEST(EncodingDocumentOps_Tests, TheKindsOfJson) {
    auto j = value_of(json::parse(R"({"n": null, "t": true, "f": false, "i": -5, "u": 18446744073709551615,
        "d": 1.5, "big": 123456789012345678901234567890, "s": "x", "a": [1], "o": {"k": 1}})"));
    EXPECT_EQ(j["n"].value_kind(), value_kind::null);
    EXPECT_EQ(j["t"].value_kind(), value_kind::boolean);
    EXPECT_EQ(j["f"].value_kind(), value_kind::boolean);
    EXPECT_EQ(j["i"].value_kind(), value_kind::number);
    EXPECT_EQ(j["u"].value_kind(), value_kind::number);
    EXPECT_EQ(j["d"].value_kind(), value_kind::number);
    EXPECT_EQ(j["big"].value_kind(), value_kind::number);   // a literal kept as text
    EXPECT_EQ(j["s"].value_kind(), value_kind::string);
    EXPECT_EQ(j["a"].value_kind(), value_kind::array);
    EXPECT_EQ(j["o"].value_kind(), value_kind::map);
    EXPECT_EQ(j.value_kind(), value_kind::map);
    EXPECT_EQ(j["missing"].value_kind(), value_kind::null);
    EXPECT_EQ(json().value_kind(), value_kind::null);
    // an object past 16 members keeps an index: a map all the same
    std::string text = "{";
    for (int i = 0; i < 40; ++i) {
        text += (i ? ",\"k" : "\"k") + std::to_string(i) + "\": " + std::to_string(i);
    }
    text += "}";
    auto large = value_of(json::parse(string(text)));
    EXPECT_EQ(large.value_kind(), value_kind::map);
    EXPECT_EQ(large["k39"].value_kind(), value_kind::number);
    // keep_number_text: the literal of a fraction kept, still a number
    json::options o;
    o.keep_number_text = true;
    EXPECT_EQ(value_of(json::parse(string("1.50"), o)).value_kind(), value_kind::number);
}

TEST(EncodingDocumentOps_Tests, TheKindsOfToml) {
    auto t = value_of(toml::parse(string("s = \"x\"\ni = 7\nf = 1.5\nb = true\nod = 1979-05-27T07:32:00Z\n"
                                         "ldt = 1979-05-27T07:32:00\nld = 1979-05-27\nlt = 07:32:00\na = [1]\n[tab]\nk = 1\n")));
    EXPECT_EQ(t.value_kind(), value_kind::map);
    EXPECT_EQ(t["s"].value_kind(), value_kind::string);
    EXPECT_EQ(t["i"].value_kind(), value_kind::number);
    EXPECT_EQ(t["f"].value_kind(), value_kind::number);
    EXPECT_EQ(t["b"].value_kind(), value_kind::boolean);
    EXPECT_EQ(t["od"].value_kind(), value_kind::other);
    EXPECT_EQ(t["ldt"].value_kind(), value_kind::other);
    EXPECT_EQ(t["ld"].value_kind(), value_kind::other);
    EXPECT_EQ(t["lt"].value_kind(), value_kind::other);
    EXPECT_EQ(t["a"].value_kind(), value_kind::array);
    EXPECT_EQ(t["tab"].value_kind(), value_kind::map);
    // what is not there is an empty table
    EXPECT_EQ(t["missing"].value_kind(), value_kind::map);
    EXPECT_EQ(toml().value_kind(), value_kind::map);
}

TEST(EncodingDocumentOps_Tests, TheKindsOfYaml) {
    auto y = value_of(yaml::parse(string("n: ~\nb: true\ni: 0x1F\nf: .inf\ns: abc\nq: \"8080\"\nseq: [1]\nmap: {k: 1}\ntagged: !Ref x\n")));
    EXPECT_EQ(y.value_kind(), value_kind::map);
    EXPECT_EQ(y["n"].value_kind(), value_kind::null);
    EXPECT_EQ(y["b"].value_kind(), value_kind::boolean);
    EXPECT_EQ(y["i"].value_kind(), value_kind::number);
    EXPECT_EQ(y["f"].value_kind(), value_kind::number);
    EXPECT_EQ(y["s"].value_kind(), value_kind::string);
    EXPECT_EQ(y["q"].value_kind(), value_kind::string);   // quoted: a string, whatever it reads as
    EXPECT_EQ(y["seq"].value_kind(), value_kind::array);
    EXPECT_EQ(y["map"].value_kind(), value_kind::map);
    EXPECT_EQ(y["tagged"].value_kind(), value_kind::string);   // an application's tag keeps the kind
    EXPECT_EQ(y["missing"].value_kind(), value_kind::null);
    EXPECT_EQ(yaml().value_kind(), value_kind::null);
}

TEST(EncodingDocumentOps_Tests, TheKindsOfCborAndMessagePack) {
    const byte two[] = {byte{1}, byte{2}};
    EXPECT_EQ(cbor().value_kind(), value_kind::null);
    EXPECT_EQ(cbor::undefined().value_kind(), value_kind::null);
    EXPECT_EQ(cbor(true).value_kind(), value_kind::boolean);
    EXPECT_EQ(cbor(-3).value_kind(), value_kind::number);
    EXPECT_EQ(cbor(uint64_t(UINT64_MAX)).value_kind(), value_kind::number);
    EXPECT_EQ(cbor(1.5).value_kind(), value_kind::number);
    EXPECT_EQ(cbor(string("x")).value_kind(), value_kind::string);
    EXPECT_EQ(cbor::bytes(span<const byte>(vector<byte>(two, two + 2))).value_kind(), value_kind::bytes);
    EXPECT_EQ(cbor::array({cbor(1)}).value_kind(), value_kind::array);
    EXPECT_EQ(cbor::map({{cbor(1), cbor(2)}}).value_kind(), value_kind::map);
    EXPECT_EQ(cbor::tagged(1, cbor(1700000000)).value_kind(), value_kind::other);
    EXPECT_EQ(cbor::simple(16).value_kind(), value_kind::other);
    EXPECT_EQ(cbor::extension(5, span<const byte>(vector<byte>(two, two + 2))).value_kind(), value_kind::other);
    // -2^64, the most negative integer CBOR holds: a number
    const byte min[] = {byte{0x3B}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}};
    EXPECT_EQ(value_of(cbor::parse(span<const byte>(vector<byte>(min, min + 9)))).value_kind(), value_kind::number);
}

TEST(EncodingDocumentOps_Tests, TheKindsOfPlist) {
    const byte two[] = {byte{1}, byte{2}};
    EXPECT_EQ(plist().value_kind(), value_kind::map);
    EXPECT_EQ(plist::array({plist(1)}).value_kind(), value_kind::array);
    EXPECT_EQ(plist(string("x")).value_kind(), value_kind::string);
    EXPECT_EQ(plist(int64_t(-1)).value_kind(), value_kind::number);
    EXPECT_EQ(plist(uint64_t(UINT64_MAX)).value_kind(), value_kind::number);
    EXPECT_EQ(plist(1.5).value_kind(), value_kind::number);
    EXPECT_EQ(plist(true).value_kind(), value_kind::boolean);
    EXPECT_EQ(plist(time::datetime::from_unix_nano(0, time::zone::utc())).value_kind(), value_kind::other);
    EXPECT_EQ(plist::data(span<const byte>(vector<byte>(two, two + 2))).value_kind(), value_kind::bytes);
    EXPECT_EQ(plist::uid(7).value_kind(), value_kind::other);
    EXPECT_EQ(plist()["missing"].value_kind(), value_kind::map);
}

TEST(EncodingDocumentOps_Tests, TheKindOfAProgramsDocument) {
    EXPECT_EQ(MinDocument().value_kind(), value_kind::null);
    EXPECT_EQ(MinDocument(string("3")).value_kind(), value_kind::string);
}

// --- the questions and the conversions (DESIGN 857's table; the rows
// every format shares in tests/encoding/document_rows.h) ---

namespace {
    using sgcl_test::DocumentRow;
    using sgcl_test::expect_row;
    using sgcl_test::expect_shared_rows;
    using sgcl_test::none_row;
    using sgcl_test::number_kind;
    using sgcl_test::row;
    using sgcl_test::string_kind;
    using sgcl_test::boolean_kind;

    // the kinds of a number: an int64's and an uint64's whole value, a
    // negative int64, a value only a double holds
    constexpr auto whole = number_kind(true, true, true);
    constexpr auto negative = number_kind(true, false, true);
    constexpr auto unsigned_only = number_kind(false, true, true);
    constexpr auto double_only = number_kind(false, false, true);
}

TEST(EncodingDocumentOps_Tests, TheTableOnJson) {
    auto j = value_of(json::parse(R"({"s": "8080", "abc": "abc", "sp": " 8080", "e2": "1e2", "e": "", "w": "true",
        "n": null, "t": true, "f": false, "x": 1.5, "big": 1e30, "two": 2.0, "h": 1e2, "m": -1, "u": 18446744073709551615,
        "a": [1,2], "o": {"a":1}, "hex": "0x1F", "half": "-0.5", "past": "1e400", "low": "-9223372036854775809",
        "edge": "9223372036854775807.5", "lit": 123456789012345678901234567890, "imin": -9223372036854775808,
        "one": 1, "sw": "false"})"));
    expect_shared_rows(j["s"], j["abc"], j["sp"], j["e2"], j["e"], j["w"], &j["n"], j["t"], j["f"]);
    // DESIGN 857 point 2: 1 is an int, an uint and a double; 1.5 a double,
    // cast toward zero; 1e30 a double past every integer (no conversion to
    // one); 2.0 and 1e2 ints (JSON's grammar does not tell them apart)
    expect_row(j["one"], row("1", 1, 1, 1.0, true, whole), "1");
    expect_row(j["x"], row("1.5", 1, 1, 1.5, true, double_only), "1.5");
    // json's text of a number is its shortest form (DESIGN 785, Q5)
    expect_row(j["big"], row("1e+30", nullopt, nullopt, 1e30, true, double_only), "1e30");
    expect_row(j["two"], row("2", 2, 2, 2.0, true, whole), "2.0");
    expect_row(j["h"], row("100", 100, 100, 100.0, true, whole), "1e2");
    // -1 no uint; 2^64 - 1 an uint and no int
    expect_row(j["m"], row("-1", -1, nullopt, -1.0, true, negative), "-1");
    expect_row(j["u"], row("18446744073709551615", nullopt, UINT64_MAX, 18446744073709551615.0, true, unsigned_only), "2^64-1");
    expect_row(j["imin"], row("-9223372036854775808", INT64_MIN, nullopt, -9223372036854775808.0, true, negative), "INT64_MIN");
    expect_row(j["a"], none_row("[1,2]"), "[1,2]");
    expect_row(j["o"], none_row("{\"a\":1}"), "{\"a\":1}");
    // 0x is no number of JSON (RFC 8259 section 6)
    expect_row(j["hex"], row("0x1F", nullopt, nullopt, nullopt, nullopt, string_kind), "\"0x1F\"");
    expect_row(j["sw"], row("false", nullopt, nullopt, nullopt, false, string_kind), "\"false\"");
    // a fraction cast toward zero (-0.5 is 0 as either integer); past a
    // double: no number of either type, a number not zero as a boolean
    expect_row(j["half"], row("-0.5", 0, 0, -0.5, true, string_kind), "\"-0.5\"");
    expect_row(j["past"], row("1e400", nullopt, nullopt, nullopt, true, string_kind), "\"1e400\"");
    // -2^63-1 is past int64 and uint64, its double the nearest, -2^63; a
    // fraction at the top is cast as its nearest double, 2^63: past int64,
    // an uint64's 2^63
    expect_row(j["low"], row("-9223372036854775809", nullopt, nullopt, -9223372036854775808.0, true, string_kind), "\"-2^63-1\"");
    expect_row(j["edge"], row("9223372036854775807.5", nullopt, 9223372036854775808u, 9223372036854775808.0, true, string_kind), "\"2^63-0.5\"");
    // a literal past uint64, kept: its text, its double
    expect_row(j["lit"], row("123456789012345678901234567890", nullopt, nullopt, 123456789012345678901234567890.0, true, double_only), "literal");
    // a member not there is null
    expect_row(j["missing"], none_row(""), "missing");
    // keep_number_text: the literal as written
    json::options o;
    o.keep_number_text = true;
    auto k = value_of(json::parse(string("[1.50, 2.00]"), o));
    expect_row(k[0], row("1.50", 1, 1, 1.5, true, double_only), "1.50 kept");
    expect_row(k[1], row("2.00", 2, 2, 2.0, true, whole), "2.00 kept");
}

TEST(EncodingDocumentOps_Tests, TheTableOnToml) {
    auto t = value_of(toml::parse(string("s = \"8080\"\nabc = \"abc\"\nsp = \" 8080\"\ne2 = \"1e2\"\ne = \"\"\nw = \"true\"\n"
                                         "t = true\nf = false\nx = 1.5\nhex = 0x1F\nunder = 1_000\nshex = \"0x1F\"\ninf = inf\n"
                                         "past = 1e400\nd = 1979-05-27\na = [1, 2]\nm = -1\n[tab]\nk = 1\n")));
    // TOML has no null: what is not there is an empty table
    expect_shared_rows(t["s"], t["abc"], t["sp"], t["e2"], t["e"], t["w"], static_cast<const toml*>(nullptr), t["t"], t["f"]);
    expect_row(t["missing"], none_row(""), "missing: an empty table");
    expect_row(t["x"], row("1.5", 1, 1, 1.5, true, double_only), "1.5");
    // a number's text as written (DESIGN 785, Q5)
    expect_row(t["hex"], row("0x1F", 31, 31, 31.0, true, whole), "0x1F");
    expect_row(t["under"], row("1_000", 1000, 1000, 1000.0, true, whole), "1_000");
    expect_row(t["m"], row("-1", -1, nullopt, -1.0, true, negative), "-1");
    // a string read in TOML's grammar: 0x is a number
    expect_row(t["shex"], row("0x1F", 31, 31, 31.0, true, string_kind), "\"0x1F\"");
    // an infinity: a double, past every integer
    expect_row(t["inf"], row("inf", nullopt, nullopt, INFINITY, true, double_only), "inf");
    // past a double's range: the infinity of its sign, as TOML's value reads (text_repairs.cpp)
    expect_row(t["past"], row("1e400", nullopt, nullopt, INFINITY, true, double_only), "1e400");
    // a date: its TOML text, no string, no number (DESIGN 785, Q6)
    expect_row(t["d"], none_row("1979-05-27"), "date");
    expect_row(t["a"], none_row("[1, 2]"), "array");
    expect_row(t["tab"], none_row("k = 1\n"), "table");
    EXPECT_EQ(t["d"].as_date(), time::date(1979, 5, 27));   // the kind's own form stays optional
    // toml's as_uint (DESIGN 785, Q10): a non-negative integer
    EXPECT_EQ(t["m"].as_uint(7), 7u);
}

TEST(EncodingDocumentOps_Tests, TheTableOnYaml) {
    auto y = value_of(yaml::parse(string("s: \"8080\"\nabc: abc\nsp: \" 8080\"\ne2: \"1e2\"\ne: \"\"\nw: \"true\"\nn: ~\n"
                                         "t: true\nf: false\nx: 1.5\noct: 0o14\nshex: \"0x1F\"\ninf: .inf\nT: True\n"
                                         "seq: [1, 2]\nmap: {k: 1}\n")));
    const yaml null = y["n"];
    expect_shared_rows(y["s"], y["abc"], y["sp"], y["e2"], y["e"], y["w"], &null, y["t"], y["f"]);
    expect_row(y["x"], row("1.5", 1, 1, 1.5, true, double_only), "1.5");
    expect_row(y["oct"], row("0o14", 12, 12, 12.0, true, whole), "0o14");
    expect_row(y["shex"], row("0x1F", 31, 31, 31.0, true, string_kind), "\"0x1F\"");
    expect_row(y["inf"], row(".inf", nullopt, nullopt, INFINITY, true, double_only), ".inf");
    // YAML 1.2's core schema: True is a boolean
    expect_row(y["T"], row("True", 1, 1, 1.0, true, boolean_kind), "True");
    expect_row(y["seq"], none_row("- 1\n- 2\n"), "sequence");
    expect_row(y["map"], none_row("k: 1\n"), "mapping");
    expect_row(y["missing"], none_row(""), "missing");
}

TEST(EncodingDocumentOps_Tests, TheTableOnCbor) {
    const byte two[] = {byte{1}, byte{2}};
    const vector<byte> data(two, two + 2);
    const cbor null;
    expect_shared_rows(cbor(string("8080")), cbor(string("abc")), cbor(string(" 8080")), cbor(string("1e2")), cbor(string("")),
                       cbor(string("true")), &null, cbor(true), cbor(false));
    expect_row(cbor::undefined(), none_row(""), "undefined");
    expect_row(cbor(1), row("1", 1, 1, 1.0, true, whole), "1");
    expect_row(cbor(1.5), row("1.5", 1, 1, 1.5, true, double_only), "1.5");
    // a float of a whole value is an int of the document (DESIGN 857 point
    // 2); the protocols that take CBOR's integer kind alone read it through
    // src/encoding/detail/kind_values.h, unchanged
    expect_row(cbor(2.0), row("2", 2, 2, 2.0, true, whole), "2.0");
    expect_row(cbor(1e30), row("1e+30", nullopt, nullopt, 1e30, true, double_only), "1e30");
    expect_row(cbor(NAN), row("NaN", nullopt, nullopt, NAN, true, double_only), "NaN");
    expect_row(cbor(-INFINITY), row("-Infinity", nullopt, nullopt, -INFINITY, true, double_only), "-Infinity");
    expect_row(cbor(int64_t(-1)), row("-1", -1, nullopt, -1.0, true, negative), "-1");
    expect_row(cbor(UINT64_MAX), row("18446744073709551615", nullopt, UINT64_MAX, 18446744073709551615.0, true, unsigned_only), "2^64-1");
    // -2^64 and -2^63-1: past every 64-bit integer, their double
    const byte min[] = {byte{0x3B}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}, byte{0xFF}};
    expect_row(value_of(cbor::parse(span<const byte>(vector<byte>(min, min + 9)))),
               row("-18446744073709551616", nullopt, nullopt, -18446744073709551616.0, true, double_only), "-2^64");
    const byte low[] = {byte{0x3B}, byte{0x80}, byte{0}, byte{0}, byte{0}, byte{0}, byte{0}, byte{0}, byte{0}};
    // -2^63-1: past int64, its nearest double -2^63
    expect_row(value_of(cbor::parse(span<const byte>(vector<byte>(low, low + 9)))),
               row("-9223372036854775809", nullopt, nullopt, -9223372036854775808.0, true, double_only), "-2^63-1");
    // bytes, a tag: the diagnostic notation, no string (DESIGN 785, Q6)
    const cbor bytes = cbor::bytes(span<const byte>(data));
    expect_row(bytes, none_row("h'0102'"), "bytes");
    expect_row(cbor::tagged(1, cbor(1700000000)), none_row("1(1700000000)"), "tag");
    expect_row(cbor::array({cbor(1), cbor(2)}), none_row("[1, 2]"), "array");
    const cbor map = cbor::map({{cbor(1), cbor(2)}});
    const std::string map_text(map.as_string().as_string_view());
    expect_row(map, none_row(map_text.c_str()), "map");
    // as_bytes in DESIGN 713's form: the bytes, or the fallback (empty)
    EXPECT_TRUE(bytes.is_bytes());
    EXPECT_EQ(bytes.as_bytes().size(), 2u);
    EXPECT_FALSE(cbor(1).is_bytes());
    EXPECT_TRUE(cbor(1).as_bytes().empty());
    EXPECT_EQ(cbor(1).as_bytes(data.as_slice()).size(), 2u);
    const cbor ext = cbor::extension(5, span<const byte>(data));
    EXPECT_TRUE(ext.is_bytes());
    EXPECT_EQ(ext.as_bytes().size(), 2u);
}

TEST(EncodingDocumentOps_Tests, TheTableOnPlist) {
    const byte two[] = {byte{1}, byte{2}};
    // a property list has no null: what is not there is an empty dictionary
    expect_shared_rows(plist(string("8080")), plist(string("abc")), plist(string(" 8080")), plist(string("1e2")), plist(string("")),
                       plist(string("true")), static_cast<const plist*>(nullptr), plist(true), plist(false));
    expect_row(plist(int64_t(1)), row("1", 1, 1, 1.0, true, whole), "1");
    expect_row(plist(1.5), row("1.5", 1, 1, 1.5, true, double_only), "1.5");
    // a real's text as the XML form writes it
    expect_row(plist(2.0), row("2.0", 2, 2, 2.0, true, whole), "2.0");
    expect_row(plist(int64_t(-1)), row("-1", -1, nullopt, -1.0, true, negative), "-1");
    expect_row(plist(uint64_t(UINT64_MAX)), row("18446744073709551615", nullopt, UINT64_MAX, 18446744073709551615.0, true, unsigned_only), "2^64-1");
    // the XML form's integers: 0x and a sign
    expect_row(plist(string("0x1F")), row("0x1F", 31, 31, 31.0, true, string_kind), "\"0x1F\"");
    expect_row(plist(string("+5")), row("+5", 5, 5, 5.0, true, string_kind), "\"+5\"");
    expect_row(plist(time::datetime::from_unix_nano(0, time::zone::utc())), none_row("1970-01-01T00:00:00Z"), "date");
    expect_row(plist::data(span<const byte>(vector<byte>(two, two + 2))), none_row("AQI="), "data");
    expect_row(plist::uid(7), none_row("7"), "uid");
    // an array and a dictionary: their to_xml(), no conversion
    const plist array = plist::array({plist(1)});
    const std::string array_text(array.as_string().as_string_view());
    expect_row(array, none_row(array_text.c_str()), "array");
    const std::string dict_text(plist().as_string().as_string_view());
    expect_row(plist()["missing"], none_row(dict_text.c_str()), "missing: an empty dictionary");
}

TEST(EncodingDocumentOps_Tests, TheTableOnJsonTokens) {
    json::reader r(string(R"({"k": ["8080", 1.5, 2.0, true, null, "abc", 18446744073709551615, -1, false, 1e30]})"));
    vector<json::token> ts;
    while (auto t = r.next()) {
        ts.push_back(*t);
    }
    ASSERT_FALSE(r.last_error());
    ASSERT_EQ(ts.size(), 15u);
    EXPECT_EQ(ts[0].value_kind(), value_kind::other);   // {
    EXPECT_EQ(ts[1].value_kind(), value_kind::string);  // the key
    EXPECT_EQ(ts[2].value_kind(), value_kind::other);   // [
    expect_row(ts[1], row("k", nullopt, nullopt, nullopt, nullopt, string_kind), "the key");
    expect_row(ts[2], none_row("["), "[");
    expect_row(ts[3], row("8080", 8080, 8080, 8080.0, true, string_kind), "\"8080\"");
    expect_row(ts[4], row("1.5", 1, 1, 1.5, true, double_only), "1.5");
    // a token's number is its literal
    expect_row(ts[5], row("2.0", 2, 2, 2.0, true, whole), "2.0");
    expect_row(ts[6], row("true", 1, 1, 1.0, true, boolean_kind), "true");
    expect_row(ts[7], none_row(""), "null");
    expect_row(ts[8], row("abc", nullopt, nullopt, nullopt, nullopt, string_kind), "\"abc\"");
    expect_row(ts[9], row("18446744073709551615", nullopt, UINT64_MAX, 18446744073709551615.0, true, unsigned_only), "2^64-1");
    expect_row(ts[10], row("-1", -1, nullopt, -1.0, true, negative), "-1");
    expect_row(ts[11], row("false", 0, 0, 0.0, false, boolean_kind), "false");
    expect_row(ts[12], row("1e30", nullopt, nullopt, 1e30, true, double_only), "1e30");
    EXPECT_EQ(std::string(ts[1].as_string().as_string_view()), "k");
    // the copy out of the reader's block throws nothing (RULES 4 "noexcept")
    EXPECT_TRUE(noexcept(ts[1].as_string()));
    // a default-constructed token: no kind of a value, no conversion
    expect_row(json::token(), none_row(""), "a default token");
}

TEST(EncodingDocumentOps_Tests, TheTableOnAProgramsDocument) {
    // read through as_string() in JSON's grammar; is_x() through value_kind()
    expect_row(ProvidedDocument(string("8080")), row("8080", 8080, 8080, 8080.0, true, string_kind), "\"8080\"");
    expect_row(ProvidedDocument(string("true")), row("true", nullopt, nullopt, nullopt, true, string_kind), "\"true\"");
    expect_row(ProvidedDocument(string("1.5")), row("1.5", 1, 1, 1.5, true, string_kind), "\"1.5\"");
    expect_row(ProvidedDocument(), none_row(""), "null");
    expect_row(ProvidedDocument(value_kind::number, string("2.0")), row("2.0", 2, 2, 2.0, true, whole), "2.0");
    expect_row(ProvidedDocument(value_kind::number, string("1e30")), row("1e30", nullopt, nullopt, 1e30, true, double_only), "1e30");
    expect_row(ProvidedDocument(value_kind::boolean, string("true")), row("true", 1, 1, 1.0, true, boolean_kind), "true");
    expect_row(ProvidedDocument(value_kind::array, string("[1]")), none_row("[1]"), "an array");
    EXPECT_EQ(ProvidedDocument(string("3")).as_int(1), 3);
    EXPECT_EQ(ProvidedDocument(string("abc")).as_int(1), 1);
}

TEST(EncodingDocumentOps_Tests, TheFallbackIsTakenOnlyWithoutAConversion) {
    // DESIGN 857 point 3: as_x(fallback) is as_x().value_or(fallback) — a
    // conversion that exists wins over the fallback (1.5 is 1, "8080" 8080,
    // true 1), and a program asks whether one exists by the optional
    auto j = value_of(json::parse(R"({"x": 1.5, "s": "8080", "t": true, "abc": "abc", "zero": "0", "n": null, "a": [1], "big": 1e30})"));
    EXPECT_EQ(j["x"].as_int(80), 1);
    EXPECT_EQ(j["s"].as_int(80), 8080);
    EXPECT_EQ(j["t"].as_int(80), 1);
    EXPECT_EQ(j["abc"].as_int(80), 80);
    EXPECT_EQ(j["n"].as_int(80), 80);
    EXPECT_EQ(j["a"].as_int(80), 80);
    EXPECT_EQ(j["missing"].as_int(80), 80);
    EXPECT_EQ(j["big"].as_int(80), 80);
    EXPECT_EQ(j["big"].as_double(80), 1e30);
    // "abc" and "0" give the same value with a fallback of 0, and the bare
    // form tells them apart
    EXPECT_EQ(j["abc"].as_int(0), j["zero"].as_int(0));
    EXPECT_FALSE(j["abc"].as_int().has_value());
    EXPECT_EQ(j["zero"].as_int(), 0);
    if (auto v = j["zero"].as_int()) {
        EXPECT_EQ(*v, 0);   // the conversion exists, though its value is 0
    } else {
        ADD_FAILURE() << "\"0\" converts to 0";
    }
    // as_bool of a number: not zero (DESIGN 857 point 3, by analogy)
    EXPECT_EQ(j["x"].as_bool(false), true);
    EXPECT_EQ(value_of(json::parse(string("0"))).as_bool(true), false);
    EXPECT_EQ(value_of(json::parse(string("-0.0"))).as_bool(true), false);
    EXPECT_EQ(j["abc"].as_bool(true), true);
    EXPECT_EQ(j["abc"].as_bool(false), false);
    // the questions are the kind: a string "8080" is no int, a number no boolean
    EXPECT_FALSE(j["s"].is_int());
    EXPECT_FALSE(j["s"].is_double());
    EXPECT_FALSE(j["x"].is_bool());
    EXPECT_TRUE(j["t"].is_bool());
    EXPECT_FALSE(j["t"].is_int());
    // the result is an optional of two words (DESIGN 857: returned in registers)
    static_assert(std::is_same_v<decltype(j["x"].as_int()), optional<int64_t>>);
    static_assert(std::is_same_v<decltype(j["x"].as_uint()), optional<uint64_t>>);
    static_assert(std::is_same_v<decltype(j["x"].as_double()), optional<double>>);
    static_assert(std::is_same_v<decltype(j["x"].as_bool()), optional<bool>>);
    static_assert(std::is_same_v<decltype(j["x"].as_int(0)), int64_t>);
    static_assert(sizeof(optional<int64_t>) == 16 && std::is_trivially_copyable_v<optional<int64_t>>);
    // (the key a view: std's view of a char pointer is not declared
    // noexcept, so a lookup by a literal is not, though nothing throws)
    const string_view x = "x";
    static_assert(noexcept(j[x].as_int()) && noexcept(j[x].as_int(0)) && noexcept(j[x].is_int()));
}

namespace {
    // as_string(fallback) is gone (DESIGN 857 addendum): a node has one
    // as_string(), its text of every kind
    template<class D>
    concept StringWithFallback = requires(const D& d, const string& s) { d.as_string(s); };
}

static_assert(!StringWithFallback<json> && !StringWithFallback<toml> && !StringWithFallback<yaml> && !StringWithFallback<cbor>
              && !StringWithFallback<plist> && !StringWithFallback<json::token>);
static_assert(requires(const json& d) { { d.as_string() } -> std::same_as<string>; });

TEST(EncodingDocumentOps_Tests, EmptyAndTheEdges) {
    auto j = value_of(json::parse(R"({"a": [], "o": {}, "one": [1], "s": "x", "max": 9223372036854775807, "min": -9223372036854775808, "z": -0.0})"));
    EXPECT_TRUE(j["a"].empty());
    EXPECT_TRUE(j["o"].empty());
    EXPECT_FALSE(j["one"].empty());
    EXPECT_TRUE(j["s"].empty());
    EXPECT_FALSE(j.empty());
    EXPECT_EQ(j["max"].as_int(), INT64_MAX);
    EXPECT_EQ(j["min"].as_int(), INT64_MIN);
    EXPECT_EQ(j["max"].as_uint(), uint64_t(INT64_MAX));
    EXPECT_EQ(j["min"].as_uint(), nullopt);
    EXPECT_TRUE(j["z"].is_int());
    EXPECT_EQ(j["z"].as_int(5), 0);
    EXPECT_EQ(j["z"].as_bool(), false);
    EXPECT_TRUE(std::signbit(*j["z"].as_double()));
    // a default-constructed and a moved-from node: null (a value, the
    // moved-from the same) — no question true, no conversion
    json moved = j["s"];
    json to = std::move(moved);
    EXPECT_EQ(std::string(moved.as_string().as_string_view()), "x");
    EXPECT_TRUE(moved.is_string());
    EXPECT_EQ(moved.as_int(), nullopt);
    expect_row(json(), none_row(""), "a default json");
    expect_row(yaml(), none_row(""), "a default yaml");
    expect_row(cbor(), none_row(""), "a default cbor");
    expect_row(toml(), none_row(""), "a default toml: an empty table");
    EXPECT_EQ(plist().as_int(), nullopt);
    EXPECT_FALSE(plist().is_int() || plist().is_bool() || plist().is_string());
    EXPECT_EQ(json().as_int(9), 9);
    // an empty document: toml's empty table, yaml's null
    expect_row(value_of(toml::parse(string(""))), none_row(""), "an empty toml");
    expect_row(value_of(yaml::parse(string(""))), none_row(""), "an empty yaml");
    // a node of an array asked by key: null
    EXPECT_EQ(j["one"]["k"].as_int(4), 4);
    EXPECT_EQ(j["one"][5].as_int(), nullopt);
    // a long array's text whole, no cut
    std::string big = "[";
    for (int i = 0; i < 100000; ++i) {
        big += i ? ",1234567890" : "1234567890";
    }
    big += "]";
    EXPECT_EQ(value_of(json::parse(string(big))).as_string().size(), big.size());
}

// --- a document is text; == keeps the node's meaning (DESIGN 785, Q4) ---

TEST(EncodingDocumentOps_Tests, ADocumentIsText) {
    auto j = value_of(json::parse(R"({"name": "ada", "port": 8080})"));
    string name = j["name"];
    EXPECT_EQ(name, string("ada"));
    string port = j["port"];            // a number's text, built
    EXPECT_EQ(port, string("8080"));
    string_slice s(j["port"]);          // a slice of the built string, its owner
    EXPECT_EQ(std::string(s.as_string_view()), "8080");
    toml t = value_of(toml::parse(string("n = 7\n")));
    EXPECT_EQ(string(t["n"]), string("7"));
}

TEST(EncodingDocumentOps_Tests, EqualityWithAStringIsTheNodes) {
    auto j = value_of(json::parse(R"({"n": 8080, "s": "8080"})"));
    const string s("8080");
    EXPECT_FALSE(j["n"] == s);
    EXPECT_FALSE(s == j["n"]);
    EXPECT_TRUE(j["s"] == s);
    EXPECT_TRUE(s == j["s"]);
    EXPECT_TRUE(j["n"] != s);
    EXPECT_FALSE(j["n"] == "8080");
    EXPECT_TRUE(j["s"] == "8080");
    auto t = value_of(toml::parse(string("n = 8080\ns = \"8080\"\n")));
    EXPECT_FALSE(t["n"] == s);
    EXPECT_TRUE(t["s"] == s);
    auto y = value_of(yaml::parse(string("n: 8080\ns: \"8080\"\n")));
    EXPECT_FALSE(y["n"] == s);
    EXPECT_TRUE(s == y["s"]);
    EXPECT_FALSE(cbor(8080) == s);
    EXPECT_TRUE(cbor(s) == s);
    EXPECT_FALSE(plist(8080) == s);
    EXPECT_TRUE(s == plist(s));
}

TEST(EncodingDocumentOps_Tests, EqualityWithASliceIsTheNodes) {
    // a slice of characters, in either order, as a string: the node's
    // meaning, a string node of these characters (the number 8080 is no
    // "8080"; null is no "", an array no "[1,2]")
    auto j = value_of(json::parse(R"({"n": 8080, "s": "8080", "z": null, "e": "", "a": [1,2]})"));
    const string s("8080");
    const string_slice sl = s.as_slice();
    EXPECT_FALSE(j["n"] == sl);
    EXPECT_FALSE(sl == j["n"]);
    EXPECT_TRUE(j["n"] != sl);
    EXPECT_TRUE(j["s"] == sl);
    EXPECT_TRUE(sl == j["s"]);
    const string none;
    EXPECT_FALSE(j["z"] == none.as_slice());
    EXPECT_TRUE(j["e"] == none.as_slice());
    const string pair("[1,2]");
    EXPECT_FALSE(j["a"] == pair.as_slice());
    // a piece of a string: its characters
    const string longer("x8080");
    EXPECT_TRUE(j["s"] == longer.as_slice().substr(1));
    auto t = value_of(toml::parse(string("n = 8080\ns = \"8080\"\n")));
    EXPECT_FALSE(t["n"] == sl);
    EXPECT_FALSE(sl == t["n"]);
    EXPECT_TRUE(t["s"] == sl);
    EXPECT_TRUE(sl == t["s"]);
    auto y = value_of(yaml::parse(string("n: 8080\ns: \"8080\"\n")));
    EXPECT_FALSE(y["n"] == sl);
    EXPECT_FALSE(sl == y["n"]);
    EXPECT_TRUE(y["s"] == sl);
    EXPECT_TRUE(sl == y["s"]);
    EXPECT_FALSE(cbor(8080) == sl);
    EXPECT_FALSE(sl == cbor(8080));
    EXPECT_TRUE(cbor(s) == sl);
    EXPECT_TRUE(sl == cbor(s));
    EXPECT_FALSE(plist(8080) == sl);
    EXPECT_FALSE(sl == plist(8080));
    EXPECT_TRUE(plist(s) == sl);
    EXPECT_TRUE(sl == plist(s));
}

TEST(EncodingDocumentOps_Tests, EqualityWithAMutableSliceIsTheNodes) {
    // a slice of mutable characters (a vector<char>'s), the third text the
    // core provider compares a node with beside string and string_slice
    // (sgcl/core/slice.h: every character slice derives mixin::text), in
    // either order: the node's meaning, a string node of these characters
    vector<char> chars{'8', '0', '8', '0'};
    const slice<char> ms = chars.as_slice();
    vector<char> nothing;
    auto j = value_of(json::parse(R"({"n": 8080, "s": "8080", "z": null, "e": ""})"));
    EXPECT_FALSE(j["n"] == ms);
    EXPECT_FALSE(ms == j["n"]);
    EXPECT_TRUE(j["n"] != ms);
    EXPECT_TRUE(ms != j["n"]);
    EXPECT_TRUE(j["s"] == ms);
    EXPECT_TRUE(ms == j["s"]);
    EXPECT_FALSE(j["z"] == nothing.as_slice());
    EXPECT_TRUE(j["e"] == nothing.as_slice());
    auto t = value_of(toml::parse(string("n = 8080\ns = \"8080\"\n")));
    EXPECT_FALSE(t["n"] == ms);
    EXPECT_FALSE(ms == t["n"]);
    EXPECT_TRUE(t["s"] == ms);
    EXPECT_TRUE(ms == t["s"]);
    auto y = value_of(yaml::parse(string("n: 8080\ns: \"8080\"\n")));
    EXPECT_FALSE(y["n"] == ms);
    EXPECT_FALSE(ms == y["n"]);
    EXPECT_TRUE(y["s"] == ms);
    EXPECT_TRUE(ms == y["s"]);
    const string s("8080");
    EXPECT_FALSE(cbor(8080) == ms);
    EXPECT_FALSE(ms == cbor(8080));
    EXPECT_TRUE(cbor(s) == ms);
    EXPECT_TRUE(ms == cbor(s));
    EXPECT_FALSE(plist(8080) == ms);
    EXPECT_FALSE(ms == plist(8080));
    EXPECT_TRUE(plist(s) == ms);
    EXPECT_TRUE(ms == plist(s));
}

namespace {
    // Whether a < b compiles: a node has no order against text
    template<class A, class B>
    concept Orders = requires(const A& a, const B& b) { a < b; };

    template<class D>
    void expect_no_order_with_text(const char* what) {
        SCOPED_TRACE(what);
        EXPECT_FALSE((Orders<string, D>));
        EXPECT_FALSE((Orders<D, string>));
        EXPECT_FALSE((Orders<string_slice, D>));
        EXPECT_FALSE((Orders<D, string_slice>));
        EXPECT_FALSE((Orders<slice<char>, D>));
        EXPECT_FALSE((Orders<D, slice<char>>));
        EXPECT_FALSE((Orders<D, const char*>));
        // == stays: a node compares with a node and with text
        EXPECT_TRUE(req::equatable<D>);
    }
}

TEST(EncodingDocumentOps_Tests, NoOrderAgainstText) {
    // both directions of the compile-time property (RULES 7): string and
    // slice order among themselves, a node orders with no text
    EXPECT_TRUE((Orders<string, string>));
    EXPECT_TRUE((Orders<string, string_slice>));
    EXPECT_TRUE((Orders<slice<char>, string>));
    expect_no_order_with_text<json>("json");
    expect_no_order_with_text<toml>("toml");
    expect_no_order_with_text<yaml>("yaml");
    expect_no_order_with_text<cbor>("cbor");
    expect_no_order_with_text<plist>("plist");
}

// --- the 64-bit boundary (DESIGN 857 point 3: no conversion past the
// type's range; point 2: is_x() a number's kind). Expected values by hand:
// -2^63-1 = -9223372036854775809 is below INT64_MIN, its nearest double
// -2^63 (the doubles there are 2048 apart); 2^63 = 9223372036854775808 is
// past INT64_MAX and within UINT64_MAX; 2^64 = 18446744073709551616 is past
// both, a double exactly; 9007199254740993.5 lies between the doubles 2^53
// + 0 and 2^53 + 2, nearer the second, and is no integer whole; 1e-400 is
// below the least double (IEEE 754: it rounds to 0) and no integer ---

TEST(EncodingDocumentOps_Tests, TheSixtyFourBitBoundary) {
    // strings of every format: JSON's grammar (json, cbor), YAML's core
    // schema, the XML form of a property list; TOML's integers are 64-bit
    // (TOML 1.0 "Integer"), so its text past them is no number at all
    const DocumentRow below = row("-9223372036854775809", nullopt, nullopt, -9223372036854775808.0, true, string_kind);
    const DocumentRow top = row("9223372036854775808", nullopt, 9223372036854775808u, 9223372036854775808.0, true, string_kind);
    const DocumentRow past = row("18446744073709551616", nullopt, nullopt, 18446744073709551616.0, true, string_kind);
    for (const DocumentRow* r : {&below, &top, &past}) {
        const string text(r->text);
        expect_row(json(text), *r, "json");
        expect_row(cbor(text), *r, "cbor");
        expect_row(yaml(text), *r, "yaml");
        expect_row(plist(text), *r, "plist");
        expect_row(ProvidedDocument(text), *r, "a program's");
        expect_row(value_of(toml::parse(string("s = \"" + std::string(r->text) + "\"\n")))["s"],
                   row(r->text, nullopt, nullopt, nullopt, nullopt, string_kind), "toml");
    }
    // number nodes: a YAML literal, a CBOR integer (major type 1), a JSON
    // token's literal and a JSON literal kept as text
    auto y = value_of(yaml::parse(string("below: -9223372036854775809\ntop: 9223372036854775808\n")));
    const DocumentRow node = row("-9223372036854775809", nullopt, nullopt, -9223372036854775808.0, true, double_only);
    expect_row(y["below"], node, "yaml -2^63-1");
    expect_row(y["top"], row("9223372036854775808", nullopt, 9223372036854775808u, 9223372036854775808.0, true, unsigned_only), "yaml 2^63");
    const byte low[] = {byte{0x3B}, byte{0x80}, byte{0}, byte{0}, byte{0}, byte{0}, byte{0}, byte{0}, byte{0}};
    expect_row(value_of(cbor::parse(span<const byte>(vector<byte>(low, low + 9)))), node, "cbor -2^63-1");
    json::reader r(string("[-9223372036854775809]"));
    vector<json::token> ts;
    while (auto t = r.next()) {
        ts.push_back(*t);
    }
    ASSERT_EQ(ts.size(), 3u);
    expect_row(ts[1], node, "token -2^63-1");
    expect_row(value_of(json::parse(string("-9223372036854775809"))), node, "json literal -2^63-1");
    // a fraction is cast toward zero on every format, as a string and as a number
    const DocumentRow half_string = row("1.5", 1, 1, 1.5, true, string_kind);
    expect_row(json(string("1.5")), half_string, "json");
    expect_row(cbor(string("1.5")), half_string, "cbor");
    expect_row(yaml(string("1.5")), half_string, "yaml");
    expect_row(plist(string("1.5")), half_string, "plist");
    expect_row(value_of(toml::parse(string("s = \"1.5\"\n")))["s"], half_string, "toml");
    expect_row(ProvidedDocument(string("1.5")), half_string, "a program's");
    // 9007199254740993.5 and 1e-400: no integer whole (is_int false), cast
    // as their nearest doubles 2^53 + 2 and 0; a number is a double, a
    // string none
    auto expect_fraction = [](const auto& n, double d, bool number, const char* what) {
        SCOPED_TRACE(what);
        EXPECT_FALSE(n.is_int());
        EXPECT_FALSE(n.is_uint());
        EXPECT_EQ(n.as_int(80), int64_t(d));
        EXPECT_EQ(n.as_uint(80), uint64_t(d));
        EXPECT_EQ(n.is_double(), number);
        EXPECT_EQ(n.as_double(), d);
        EXPECT_EQ(n.as_bool(), d != 0);
    };
    const string wide("9007199254740993.5");
    expect_fraction(json(wide), 9007199254740994.0, false, "json string");
    expect_fraction(cbor(wide), 9007199254740994.0, false, "cbor string");
    expect_fraction(yaml(wide), 9007199254740994.0, false, "yaml string");
    expect_fraction(plist(wide), 9007199254740994.0, false, "plist string");
    auto t = value_of(toml::parse(string("w = 9007199254740993.5\ntiny = 1e-400\ns = \"9007199254740993.5\"\n")));
    expect_fraction(t["w"], 9007199254740994.0, true, "toml float");
    expect_fraction(t["tiny"], 0.0, true, "toml 1e-400");
    expect_fraction(t["s"], 9007199254740994.0, false, "toml string");
    auto yf = value_of(yaml::parse(string("w: 9007199254740993.5\ntiny: 1e-400\n")));
    expect_fraction(yf["w"], 9007199254740994.0, true, "yaml float");
    expect_fraction(yf["tiny"], 0.0, true, "yaml 1e-400");
    // 0.99999999999999999 (17 digits) lies nearer 1.0 than the double
    // below it, 1 - 2^-53: a fraction that rounds to a whole double
    auto nines = value_of(toml::parse(string("n = 0.99999999999999999\n")));
    expect_fraction(nines["n"], 1.0, true, "toml 0.99999999999999999");
    expect_fraction(value_of(yaml::parse(string("n: 0.99999999999999999\n")))["n"], 1.0, true, "yaml 0.99999999999999999");
    expect_fraction(plist(string("0.99999999999999999")), 1.0, false, "plist 0.99999999999999999");
    // a decimal of an integer value stays that integer (2.0, 1e2); a zero
    // keeps its sign as a double (-0.0)
    auto ints = value_of(toml::parse(string("two = 2.0\nhundred = 1e2\nz = -0.0\n")));
    EXPECT_TRUE(ints["two"].is_int());
    EXPECT_EQ(ints["two"].as_int(), 2);
    EXPECT_EQ(ints["hundred"].as_int(80), 100);
    EXPECT_TRUE(ints["z"].is_int());
    EXPECT_TRUE(std::signbit(*ints["z"].as_double()));
    auto yints = value_of(yaml::parse(string("two: 2.0\nhundred: 1e2\nz: -0.0\n")));
    EXPECT_TRUE(yints["two"].is_int());
    EXPECT_EQ(yints["hundred"].as_int(80), 100);
    EXPECT_TRUE(yints["z"].is_int());
    EXPECT_TRUE(std::signbit(*yints["z"].as_double()));
}

TEST(EncodingDocumentOps_Tests, TheTopOfUint64AsADecimal) {
    // a decimal text at 2^64 (the text deciding on toml, yaml and plist as
    // on json). By hand: 18446744073709551615 = 2^64 - 1 = UINT64_MAX, an
    // uint64 exactly, though its nearest double is 2^64 (the doubles below
    // 2^64 are 2048 apart: every whole number from 2^64 - 1024 up rounds to
    // 2^64); 18446744073709551616 = 2^64 is past UINT64_MAX: no integer, the
    // double 2^64 exactly; both past INT64_MAX
    const DocumentRow max = row("18446744073709551615.0", nullopt, UINT64_MAX, 18446744073709551616.0, true, string_kind);
    const DocumentRow wide = row("18446744073709551616.0", nullopt, nullopt, 18446744073709551616.0, true, string_kind);
    const DocumentRow max_e = row("1.8446744073709551615e19", nullopt, UINT64_MAX, 18446744073709551616.0, true, string_kind);
    for (const DocumentRow* r : {&max, &wide, &max_e}) {
        const std::string text(r->text);
        expect_row(json(string(text)), *r, "json string");
        expect_row(cbor(string(text)), *r, "cbor string");
        expect_row(yaml(string(text)), *r, "yaml string");
        expect_row(plist(string(text)), *r, "plist string");
        expect_row(ProvidedDocument(string(text)), *r, "a program's string");
        expect_row(value_of(toml::parse(string("s = \"" + text + "\"\n")))["s"], *r, "toml string");
        // a float literal of toml and of yaml, kept as its text: a number
        DocumentRow literal = *r;
        literal.is_string = false;
        literal.is_uint = r->u.has_value();
        literal.is_double = true;
        expect_row(value_of(toml::parse(string("n = " + text + "\n")))["n"], literal, "toml float");
        expect_row(value_of(yaml::parse(string("n: " + text + "\n")))["n"], literal, "yaml float");
    }
    // the negative: -(2^64 - 1) is below INT64_MIN, an integer past 64 bits
    // (no integer of either type), its nearest double -2^64
    const DocumentRow low = row("-18446744073709551615.0", nullopt, nullopt, -18446744073709551616.0, true, string_kind);
    expect_row(json(string(low.text)), low, "json string");
    expect_row(yaml(string(low.text)), low, "yaml string");
    expect_row(plist(string(low.text)), low, "plist string");
    expect_row(value_of(toml::parse(string("s = \"-18446744073709551615.0\"\n")))["s"], low, "toml string");
}

TEST(EncodingDocumentOps_Tests, AYamlFloatOfAnIntegersText) {
    // an integer's text under !!float — decimal, 0x or 0o — is the integer it
    // writes, whatever its spelling (the text decides; a 0x text is an
    // integer's text). By hand: 0x20000000000001 = 0o400000000000000001 =
    // 2^53 + 1 = 9007199254740993, an int64 exactly; its nearest double 2^53
    // = 9007199254740992 (halfway to 2^53 + 2, to the even one); 0x10 is 16
    auto tagged = value_of(yaml::parse(string("g: !!float 0x10\n"
                                              "d: !!float 9007199254740993\n"
                                              "h: !!float 0x20000000000001\n"
                                              "o: !!float 0o400000000000000001\n")));
    EXPECT_TRUE(tagged["g"].is_int());
    EXPECT_EQ(tagged["g"].as_int(80), 16);
    EXPECT_EQ(tagged["g"].as_double(), 16.0);
    for (const char* key : {"d", "h", "o"}) {
        SCOPED_TRACE(key);
        const yaml& n = tagged[string(key)];
        EXPECT_EQ(n.type(), yaml::kind::floating);
        EXPECT_TRUE(n.is_int());
        EXPECT_TRUE(n.is_uint());
        EXPECT_EQ(n.as_int(), 9007199254740993);
        EXPECT_EQ(n.as_int(80), 9007199254740993);
        EXPECT_EQ(n.as_uint(80), 9007199254740993u);
        EXPECT_TRUE(n.is_double());
        EXPECT_EQ(n.as_double(), 9007199254740992.0);
        EXPECT_EQ(n.as_bool(), true);
    }
}

TEST(EncodingDocumentOps_Tests, ThePlistSignOfAStringsNumber) {
    // the XML form's reader takes a '+' and then a '-' ("+-5" reads as -5, as
    // the reader has it on the package's base); the number's sign is the
    // value's, never the text's first character
    expect_row(plist(string("+-5")), row("+-5", -5, nullopt, -5.0, true, string_kind), "\"+-5\"");
    expect_row(plist(string("-5")), row("-5", -5, nullopt, -5.0, true, string_kind), "\"-5\"");
    expect_row(plist(string("+-2.5")), row("+-2.5", -2, nullopt, -2.5, true, string_kind), "\"+-2.5\"");
}

// --- the oracle of the number classes: python3's int, float and decimal
// (RULES 7: expected values from a reference). For every literal of a list
// of edges and generated ones, python3 prints the conversions and the
// questions DESIGN 857 points 2 and 3 give: a JSON number written as an
// integer is its value exactly (a 64-bit integer, else its nearest double,
// else none past a double's range), one written with a fraction or an
// exponent is its double (a json node keeps a double, DESIGN 785 R4); a
// string is read by its text: a whole decimal exactly, a fraction through
// its nearest double. is_int: a whole value in [-2^63, 2^63); is_uint in
// [0, 2^64); is_double: a double exists; a conversion to an integer
// truncates toward zero within the type's range (-0.5 is 0 as an uint64),
// none past it; as_bool: not zero (a number past a double's range too).
// The deliberate difference from Go: Go's encoding/json decodes 2.0 and
// 1e2 into an int64 not at all (strconv.ParseInt refuses the text); a
// document here takes them, as JSON's grammar does not tell them from 2 and
// 100 (DESIGN 857 point 2). ---

namespace {
    const char* number_oracle = R"PY(
import math, signal, sys
from decimal import Decimal, localcontext
signal.alarm(60)

def classes(text, string):
    with localcontext() as ctx:
        ctx.prec = 4000
        exact = Decimal(text)
        whole = exact == exact.to_integral_value()
    try:
        d = float(text)
    except OverflowError:
        d = math.inf
    if math.isinf(d):
        d = None
    if not any(c in text for c in '.eE') or (string and whole):
        # the value exactly: a 64-bit integer, else its nearest double
        v = int(exact)
        if -2**63 <= v < 2**64:
            i = v if v < 2**63 else None
            u = v if v >= 0 else None
            dd = float(v)
        else:
            i = u = None
            try:
                dd = float(v)
            except OverflowError:
                dd = None
        b = v != 0
    else:
        # the double, cast toward zero within each type's range
        dd = d
        i = u = None
        if dd is not None:
            if -2**63 <= dd < 2**63:
                i = int(dd)
            if -1 < dd < 2**64:
                u = int(dd)
        b = dd != 0 if dd is not None else True
    integral = dd is not None and dd == math.trunc(dd)
    is_int = i is not None and integral
    is_uint = u is not None and integral
    is_double = dd is not None
    return i, u, dd, b, is_int, is_uint, is_double

def fmt(v):
    return '-' if v is None else (repr(v) if isinstance(v, float) else str(int(v)))

for line in open(sys.argv[1]):
    t = line.strip()
    if not t:
        continue
    out = []
    for string in (False, True):
        i, u, dd, b, is_int, is_uint, is_double = classes(t, string)
        out += [fmt(i), fmt(u), fmt(dd), '1' if b else '0']
        if not string:
            out += ['1' if is_int else '0', '1' if is_uint else '0', '1' if is_double else '0']
    print(' '.join(out))
)PY";
}

namespace {
    // A command's output; false where it fails (or python3 stops at its cap)
    bool run_oracle(const std::string& cmd, std::string& out) {
        out.clear();
        FILE* p = popen(cmd.c_str(), "r");
        if (!p) {
            return false;
        }
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
            out.append(buf, n);
        }
        return pclose(p) == 0;
    }

    // The literals: the edges of int64, uint64, 2^53 and a double's range,
    // each as an integer, with ".0" and with an exponent, and a generated
    // spread of mantissas of 1 to 25 digits under exponents from -330 to
    // 330 (a fixed generator: the same list every run)
    std::vector<std::string> oracle_literals() {
        std::vector<std::string> out = {
            "0", "-0", "1", "-1", "0.0", "-0.0", "2.0", "1e2", "1E2", "1e+2", "100e-2", "1.5", "-1.5", "0.5", "-0.5",
            "-0.99", "0.99999999999999999", "1e30", "-1e30", "1e308", "1.7976931348623157e308", "1.7976931348623159e308",
            "4.9e-324", "2.4e-324", "1e-400", "1e400", "-1e400", "9007199254740992", "9007199254740993",
            "9007199254740993.0", "9007199254740993.5", "9223372036854775807", "9223372036854775808",
            "9223372036854775807.0", "9223372036854775807.5", "9223372036854775808.0", "-9223372036854775808",
            "-9223372036854775809", "-9223372036854775808.0", "-9223372036854775808.5", "-9223372036854776832.0",
            "18446744073709551615", "18446744073709551616", "18446744073709551615.0", "18446744073709551616.0",
            "1.8446744073709551615e19", "1.8446744073709552e19", "-18446744073709551615", "-18446744073709551616",
            "-18446744073709551617", "123456789012345678901234567890", "-123456789012345678901234567890",
            "1" + std::string(310, '0'), "-1" + std::string(310, '0'), "1" + std::string(400, '0')};
        uint64_t x = 0x9E3779B97F4A7C15u;
        auto next = [&x] {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            return x;
        };
        for (int k = 0; k < 1500; ++k) {
            const int digits = 1 + int(next() % 25);
            std::string m;
            for (int i = 0; i < digits; ++i) {
                m += char('0' + (i == 0 ? 1 + next() % 9 : next() % 10));
            }
            std::string t = (next() & 1) ? "-" : "";
            switch (next() % 4) {
                case 0: t += m; break;   // an integer
                case 1: t += m + ".0"; break;
                case 2: {
                    const size_t at = 1 + next() % m.size();
                    t += m.substr(0, at) + (at < m.size() ? "." + m.substr(at) : "");
                    break;
                }
                default: t += m + "e" + std::to_string(int(next() % 661) - 330); break;
            }
            out.push_back(t);
        }
        return out;
    }

    sgcl::optional<int64_t> oracle_int(const std::string& f) {
        return f == "-" ? sgcl::nullopt : sgcl::optional<int64_t>(std::strtoll(f.c_str(), nullptr, 10));
    }

    sgcl::optional<uint64_t> oracle_uint(const std::string& f) {
        return f == "-" ? sgcl::nullopt : sgcl::optional<uint64_t>(std::strtoull(f.c_str(), nullptr, 10));
    }

    sgcl::optional<double> oracle_double(const std::string& f) {
        return f == "-" ? sgcl::nullopt : sgcl::optional<double>(std::strtod(f.c_str(), nullptr));
    }
}

TEST(EncodingDocumentOps_Tests, TheNumberClassesAgainstPython) {
    std::string out;
    if (!run_oracle("python3 -c 'import decimal' 2>/dev/null", out)) {
        GTEST_SKIP() << "no python3";
    }
    const auto literals = oracle_literals();
    const std::string dir = ::testing::TempDir();
    const std::string list = dir + "/sgcl_document_numbers.txt";
    const std::string script = dir + "/sgcl_document_numbers.py";
    {
        std::ofstream l(list);
        for (const auto& t : literals) {
            l << t << '\n';
        }
        std::ofstream s(script);
        s << number_oracle;
    }
    const bool ran = run_oracle("python3 -I '" + script + "' '" + list + "'", out);
    std::remove(list.c_str());
    std::remove(script.c_str());
    ASSERT_TRUE(ran) << "the oracle failed or ran past its 60 s cap";
    std::istringstream lines(out);
    size_t compared = 0, dropped = 0;
    for (const auto& t : literals) {
        std::string line;
        ASSERT_TRUE(std::getline(lines, line)) << t;
        std::istringstream f(line);
        std::string ni, nu, nd, nb, nis_int, nis_uint, nis_double, si, su, sd, sb;
        f >> ni >> nu >> nd >> nb >> nis_int >> nis_uint >> nis_double >> si >> su >> sd >> sb;
        SCOPED_TRACE(t);
        // the number node
        auto parsed = json::parse(string(t));
        if (!parsed) {
            ++dropped;   // a literal past a double's range is refused by json's reader
        } else {
            const json& n = *parsed;
            EXPECT_EQ(n.as_int(), oracle_int(ni));
            EXPECT_EQ(n.as_uint(), oracle_uint(nu));
            sgcl_test::expect_double(n.as_double(), oracle_double(nd), "as_double()");
            EXPECT_EQ(n.as_bool(), nb == "1");
            EXPECT_EQ(n.is_int(), nis_int == "1");
            EXPECT_EQ(n.is_uint(), nis_uint == "1");
            EXPECT_EQ(n.is_double(), nis_double == "1");
            EXPECT_FALSE(n.is_bool() || n.is_string());
            ++compared;
        }
        // the string node: the text read in JSON's grammar, no question true
        const json s{string(t)};
        EXPECT_EQ(s.as_int(), oracle_int(si));
        EXPECT_EQ(s.as_uint(), oracle_uint(su));
        sgcl_test::expect_double(s.as_double(), oracle_double(sd), "a string's as_double()");
        EXPECT_EQ(s.as_bool(), sb == "1");
        EXPECT_FALSE(s.is_int() || s.is_uint() || s.is_double() || s.is_bool());
        const cbor c{string(t)};
        EXPECT_EQ(c.as_int(), oracle_int(si));
        EXPECT_EQ(c.as_uint(), oracle_uint(su));
        sgcl_test::expect_double(c.as_double(), oracle_double(sd), "a cbor string's as_double()");
    }
    // the inputs json's reader refuses (past a double's range) are counted
    std::printf("[ oracle ] %zu literals: %zu number nodes compared, %zu refused by the reader\n", literals.size(), compared, dropped);
    EXPECT_GE(compared, literals.size() * 9 / 10);
}
