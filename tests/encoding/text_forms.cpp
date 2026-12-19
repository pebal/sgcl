//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of encoding's document formats (DESIGN 962, 969). What only
// reads its text takes a string_view, so every text a caller holds passes as
// it is: parse of json, xml, yaml, toml, ini, dotenv, csv, plist, json_schema,
// xml_schema and asn1::oid, asn1's restricted strings, the lookups by name of
// every document (one form, string_view alone), load's and save's path
// (mixin::file_format's: a string of the path made beside the open, DESIGN
// 970), xml's attribute,
// child and erase, and the writers' names and texts. A text built per call (a
// document node, a class with as_string() alone) has no view and passes
// through its as_string(), spelled at the call. What keeps its text keeps
// const string& (the constructors of the documents, the path of the mapped
// json::load<T> and xml::load<T>, json::query,
// xml::select and children, set, the readers, xml_schema::validate of a text,
// canonicalize), which takes every text but a std::string_view, whose copy is
// spelled at the call, string(sv) (DESIGN 985). The literal constructors of
// asn1::oid and xml_schema take a string_view and refuse a null pointer and a
// literal 0; json, yaml and cbor keep their null constructor, toml and plist
// have none, and a key of yaml or cbor of another kind than text is a node of
// the document (or, for cbor, what makes one: a boolean, a float).
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/dotenv.h>
#include <sgcl/encoding/ini.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/json_schema.h>
#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/encoding/yaml.h>
#include <sgcl/io/io.h>
#include <tests/common/text_kinds.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    using namespace encoding;

    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[16] = "name";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("name"); }
    };

    // Every form that only reads its text, called with an argument of type A
    template<class A>
    concept ReadsText = requires(const A& a) {
        json::parse(a); json::parse(a, json::options{}); json::parse<int64_t>(a);
        xml::parse(a); xml::parse(a, xml::options{});
        yaml::parse(a); yaml::parse(a, yaml::options{}); yaml::parse_all(a); yaml::parse_all(a, yaml::options{});
        toml::parse(a); toml::parse(a, toml::options{});
        ini::parse(a); ini::parse(a, ini::options{});
        dotenv::parse(a); dotenv::parse(a, dotenv::options{});
        csv::parse(a); csv::parse(a, csv::options{});
        plist::parse(a); json_schema::parse(a); xml_schema::parse(a);
        asn1::oid::parse(a); asn1::utf8_string(a); asn1::printable_string(a); asn1::ia5_string(a);
        asn1::numeric_string(a); asn1::visible_string(a); asn1::bmp_string(a);
        xml::canonical_algorithm(a);
    };

    // The lookups by name, one form each
    template<class A>
    concept LooksUp = requires(const A& a, const json& j, const xml& x, const yaml& y, const toml& t, const cbor& c,
                               const plist& p, const ini& i, const dotenv& d, const csv::row& r) {
        j[a]; j.contains(a); j.erase(a); j.at_path(a); j.set_path(a, json()); j.erase_path(a);
        x.attribute(a); x.attribute(a, string()); x.child(a); x.erase(a);
        y[a]; t[a]; t.contains(a); t.erase(a); c[a]; p[a]; p.contains(a); p.erase(a);
        i.contains(a); i.contains(a, a); i.get(a, a); i.get(a, a, string()); i.get_int(a, a); i.get_double(a, a, 1.0);
        i.get_bool(a, a); i.erase(a); i.erase(a, a);
        d.contains(a); d.get(a); d.get(a, string()); d.get_int(a, 1); d.get_double(a); d.get_bool(a, true); d.erase(a);
        r[a]; r.get(a, string());
    };

    // A path that is only opened, and the writers' names and texts
    template<class A>
    concept ReadsPathOrName = requires(const A& a, const json& j, const xml& x, const plist& p,
                                       const json::writer& jw, const xml::writer& xw) {
        j.save(a); json::save(a, int64_t(1)); x.save(a); xml::save(a, a, int64_t(1)); p.save(a);
        json::load(a); xml::load(a);
        xml::from(a, int64_t(1)); xml::stringify(a, int64_t(1));
        jw.key(a); xw.start(a); xw.attribute(a, a); xw.text(a); xw.cdata(a); xw.comment(a); xw.instruction(a, a);
        xw.value(a, int64_t(1)); avro_schema::of<int64_t>({}, a);
    };

    // What keeps its text: const string&
    template<class A>
    concept KeepsText = requires(const A& a, const json& j, const xml& x, const yaml& y, const toml& t,
                                 const ini& i, const dotenv& d, const xml_schema& s) {
        json(a); yaml(a); toml(a); cbor(a); plist(a); xml(a); xml(a, a); xml::text_node(a); xml::comment(a);
        xml::instruction(a, a); j.query(a); x.select(a); x.children(a);
        j.set(a, json()); x.set(a, a); t.set(a, toml()); i.set(a, a, a); d.set(a, a); yaml::tagged(a, y);
        xml::reader(a); xml::canonicalize(a); s.validate(a);
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, explicit by DESIGN 985
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct RT { static constexpr bool value = ReadsText<A>; };
    template<class A> struct LU { static constexpr bool value = LooksUp<A>; };
    template<class A> struct RP { static constexpr bool value = ReadsPathOrName<A>; };
    template<class A> struct KT { static constexpr bool value = KeepsText<A>; };

    template<class T>
    concept MadeOfText = requires(const T& t) { T(t); };

    template<class T, class A>
    concept Constructs = requires(const A& a) { T(a); };

    template<class T>
    concept TakesZero = requires { T(0); };

    // A char array's own constructor, explicit: an array of either
    // constness takes it, and no array converts by itself
    template<class T, size_t N>
    constexpr bool from_array = std::is_constructible_v<T, const char (&)[N]> && std::is_constructible_v<T, char (&)[N]>
                             && !std::is_convertible_v<const char (&)[N], T>;

    // A text in an array without its NUL, and after it in memory a text a
    // read past the array's end would take in
    template<size_t N>
    struct Unterminated {
        char text[N];
        char after[16];
    };

    template<size_t M>
    Unterminated<M - 1> unterminated(const char (&text)[M], const char* after) {
        Unterminated<M - 1> u{};
        for (size_t i = 0; i + 1 < M; ++i) {
            u.text[i] = text[i];
        }
        for (size_t i = 0; after[i] != 0 && i + 1 < sizeof u.after; ++i) {
            u.after[i] = after[i];
        }
        return u;
    }

    template<class D, class K>
    concept KeyOf = requires(const D& d, const K& k) { d[k]; };
}

TEST(EncodingTextForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RT> && every_text<LU> && every_text<RP>);
    static_assert(!ReadsText<Built> && !LooksUp<Built> && !ReadsPathOrName<Built>);
    static_assert(!ReadsText<int*> && !ReadsText<double> && !LooksUp<int*>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!ReadsText<json> && !ReadsText<xml> && !ReadsText<yaml>);
    static_assert(requires(const json& n, const json& j) { json::parse(n.as_string()); j[n.as_string()]; });
    const json doc = value_of(json::parse(R"({"name": "a", "a": 7})"));
    EXPECT_EQ(doc[doc["name"].as_string()].as_int(), 7);
    EXPECT_EQ(doc[Built().as_string()].as_string(), "a");
    EXPECT_EQ(doc[Viewed()].as_string(), "a");
}

TEST(EncodingTextForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KT> && KeepsText<Built>);
    static_assert(!KeepsText<std::string_view> && !KeepsText<std::nullptr_t> && !KeepsText<int*> && !KeepsText<double>);
    // a std::string_view reaches a kept form through a copy spelled at the call
    static_assert(requires(std::string_view v, const json& j) { json(string(v)); j.query(string(v)); });
}

// Every kind of text parses and looks up alike
TEST(EncodingTextForms_Tests, EveryKindReadsAlike) {
    using sgcl_test::each_text_and_view;
    using sgcl_test::same_as_string_and_view;
    same_as_string_and_view(each_text_and_view(R"({"k": [1, 2]})", [](const auto& t) { return value_of(json::parse(t)).to_string(); }));
    same_as_string_and_view(each_text_and_view("<r a=\"1\"><c/></r>", [](const auto& t) { return value_of(xml::parse(t)).to_string(); }));
    same_as_string_and_view(each_text_and_view("k: [1, 2]\n", [](const auto& t) { return value_of(yaml::parse(t)).to_string(); }));
    same_as_string_and_view(each_text_and_view("k = [1, 2]\n", [](const auto& t) { return value_of(toml::parse(t)).to_string(); }));
    same_as_string_and_view(each_text_and_view("[s]\nk = v\n", [](const auto& t) { return value_of(ini::parse(t)).to_string(); }));
    same_as_string_and_view(each_text_and_view("K=v\n", [](const auto& t) { return value_of(dotenv::parse(t)).to_string(); }));
    same_as_string_and_view(each_text_and_view("a,b\n1,2\n", [](const auto& t) { return value_of(csv::parse(t)).size(); }));
    same_as_string_and_view(each_text_and_view("1.2.840.113549", [](const auto& t) { return value_of(asn1::oid::parse(t)).to_string(); }));
    // a text the parser refuses, refused alike, at the same place
    same_as_string_and_view(each_text_and_view("{\"k\": }", [](const auto& t) { return error_of(json::parse(t)).offset(); }));
    const json j = value_of(json::parse(R"({"name": 1})"));
    same_as_string_and_view(each_text_and_view("name", [&](const auto& t) { return j[t].as_int(); }));
    const xml x = value_of(xml::parse("<r name=\"v\"/>"));
    same_as_string_and_view(each_text_and_view("name", [&](const auto& t) { return x.attribute(t).value_or(string("none")); }));
    const yaml y = value_of(yaml::parse("name: 2\n"));
    same_as_string_and_view(each_text_and_view("name", [&](const auto& t) { return y[t].to_string(); }));
}

// The literal constructors that take a string_view refuse a null pointer and
// a literal 0, which a C++20 string_view takes and reads past nothing
TEST(EncodingTextForms_Tests, LiteralConstructorsRefuseNull) {
    static_assert(Constructs<asn1::oid, const char*> && Constructs<asn1::oid, std::string_view> && Constructs<asn1::oid, string>);
    static_assert(!Constructs<asn1::oid, std::nullptr_t> && !Constructs<asn1::oid, int>);
    static_assert(!TakesZero<asn1::oid> && TakesZero<json> && TakesZero<yaml> && TakesZero<cbor> && TakesZero<toml>);
    static_assert(Constructs<xml_schema, const char*> && Constructs<xml_schema, std::string_view> && Constructs<xml_schema, string>);
    static_assert(!Constructs<xml_schema, std::nullptr_t> && !TakesZero<xml_schema>);
    // explicit: a text never becomes one by itself
    static_assert(!std::is_convertible_v<const char*, asn1::oid> && !std::is_convertible_v<std::string_view, xml_schema>);
    EXPECT_EQ(asn1::oid("2.5.4.3").to_string(), "2.5.4.3");
}

// The documents keep their constructors of values: a null pointer is the null
// of json, yaml and cbor, a literal 0 the integer, a literal the string; toml
// and plist have no null, and a null pointer is their empty string
TEST(EncodingTextForms_Tests, DocumentsPickTheirConstructors) {
    EXPECT_TRUE(json(nullptr).is_null());
    EXPECT_TRUE(json(0).is_int() && json(0).as_int() == 0);
    EXPECT_EQ(json("x").as_string(), "x");
    EXPECT_TRUE(yaml(nullptr).is_null());
    EXPECT_EQ(yaml(0).to_string(), yaml(int64_t(0)).to_string());
    EXPECT_TRUE(yaml("x").is_string());
    EXPECT_TRUE(cbor(nullptr).is_null());
    EXPECT_EQ(cbor(0), cbor(int64_t(0)));
    EXPECT_TRUE(cbor("x").is_text());
    EXPECT_TRUE(toml(nullptr).is_string() && toml(nullptr).as_string().empty());
    EXPECT_TRUE(toml(0).is_integer());
    EXPECT_TRUE(plist(nullptr).is_string() && plist(nullptr).as_string().empty());
    EXPECT_EQ(plist(0).as_int(), optional<int64_t>(0));
}

// A key of yaml and cbor: a text takes the view's form, a node of any kind its
// own; an integer is cbor's index or integer key, a boolean or a float a key of
// its kind; yaml's integer is an index
TEST(EncodingTextForms_Tests, NodeKeysTakeTheirOwnForm) {
    const yaml y = value_of(yaml::parse("name: 1\n!t name: 2\n3: 4\n"));
    EXPECT_EQ(y["name"].to_string(), y[yaml("name")].to_string());
    EXPECT_EQ(y[yaml::tagged("!t", yaml("name"))].to_string(), yaml(2).to_string());
    EXPECT_EQ(y[yaml(3)].to_string(), yaml(4).to_string());
    EXPECT_TRUE(y[size_t(0)].is_null());   // a mapping has no index
    const cbor c = cbor::map({{"name", 1}, {true, 2}, {1.5, 3}, {7, 4}});
    EXPECT_EQ(c["name"], cbor(1));
    EXPECT_EQ(c[string("name")], cbor(1));
    EXPECT_EQ(c[cbor("name")], cbor(1));
    EXPECT_EQ(c[true], cbor(2));
    EXPECT_EQ(c[1.5], cbor(3));
    EXPECT_EQ(c[7], cbor(4));
    static_assert(requires(const cbor& n) { n[std::string_view("k")]; n[cbor()]; n[true]; n[0.5]; n[1]; });
    static_assert(!KeyOf<yaml, json> && !KeyOf<yaml, cbor> && KeyOf<yaml, yaml> && KeyOf<cbor, cbor>);
    // nullptr is the null key of cbor and yaml, as their constructors and
    // contains(nullptr) read it, never a text (a C++20 view takes it)
    EXPECT_EQ(cbor::map({{nullptr, 1}})[nullptr], cbor(1));
    EXPECT_EQ(cbor::map({{nullptr, 1}, {"k", 2}})[nullptr], cbor::map({{nullptr, 1}, {"k", 2}})[cbor()]);
    EXPECT_TRUE(cbor::map({{"k", 2}})[nullptr].is_null() && cbor(5)[nullptr].is_null());
    const yaml tilde = value_of(yaml::parse("~: 5\nk: v\n"));
    EXPECT_EQ(tilde[nullptr].to_string(), yaml(5).to_string());
    EXPECT_EQ(tilde[nullptr].to_string(), tilde[yaml()].to_string());
    EXPECT_TRUE(value_of(yaml::parse("k: v\n"))[nullptr].is_null());
    // a literal 0 stays the index or integer key
    EXPECT_EQ(cbor::array({cbor(7)})[0], cbor(7));
    EXPECT_EQ(value_of(yaml::parse("[7]"))[0].to_string(), yaml(7).to_string());
    static_assert(KeyOf<cbor, std::nullptr_t> && KeyOf<yaml, std::nullptr_t>);
    // json, toml, plist and a csv row have no null key: their keys are text,
    // and the null pointer's lookup does not compile (a literal 0 is the index)
    static_assert(!KeyOf<json, std::nullptr_t> && !KeyOf<toml, std::nullptr_t> && !KeyOf<plist, std::nullptr_t>
                  && !KeyOf<csv::row, std::nullptr_t>);
    static_assert(KeyOf<json, int> && KeyOf<toml, int> && KeyOf<plist, int> && KeyOf<csv::row, int>);
    static_assert(requires(const json& j, const toml& t, const plist& p, const csv::row& r) { j[0]; t[0]; p[0]; r[0]; });
    EXPECT_EQ(value_of(json::parse("[3]"))[0].as_int(), 3);
}

// json's lookup of a view (DESIGN 969), the view hashed at each call (no
// string keeps its hash): in a line by the hash each key keeps and then the
// characters, in an index by the hash; every place of the key found, and an
// absent key of a length some key has
TEST(EncodingTextForms_Tests, JsonLookupOfAView) {
    const json j = value_of(json::parse(R"({"a": 1, "bb": 2, "cc": 3, "dd": 4, "": 5, "eee": 6})"));
    EXPECT_EQ(j["a"].as_int(), 1);       // the only key as long
    EXPECT_EQ(j["bb"].as_int(), 2);      // the first key as long
    EXPECT_EQ(j["cc"].as_int(), 3);      // past it
    EXPECT_EQ(j["dd"].as_int(), 4);
    EXPECT_EQ(j[""].as_int(), 5);        // the empty key
    EXPECT_EQ(j["eee"].as_int(), 6);
    EXPECT_TRUE(j["zz"].is_null());      // absent, keys as long before it
    EXPECT_TRUE(j["ffff"].is_null());    // absent, no key as long
    EXPECT_TRUE(j.contains("dd") && !j.contains("zz") && !j.contains("ffff") && j.contains(""));
    EXPECT_TRUE(json()["a"].is_null() && json(1)["a"].is_null() && !json().contains(""));
    // keys of one length, the one looked for the last of them
    const json alike = value_of(json::parse(R"({"k0": 0, "k1": 1, "k2": 2, "k3": 3})"));
    EXPECT_EQ(alike[string("k3")].as_int(), 3);
    EXPECT_EQ(alike[string("k0")].as_int(), 0);
    EXPECT_TRUE(alike["k4"].is_null());
    // an object past the line's size, through its index
    std::string big_text = "{";
    for (int i = 0; i < 200; ++i) {
        big_text += (i ? ",\"key" : "\"key") + std::to_string(i) + "\": " + std::to_string(i);
    }
    big_text += "}";
    const json big = value_of(json::parse(big_text));
    EXPECT_EQ(big["key0"].as_int(), 0);
    EXPECT_EQ(big["key199"].as_int(), 199);
    EXPECT_TRUE(big["key200"].is_null() && big.contains("key77") && !big.contains("key"));
}

// A char array given to a literal constructor is read up to its first NUL or
// its end, never past (DESIGN 980): xml_schema's array form, the better match
// for an array, and asn1::oid's consteval one; a string and a char pointer
// take the view's form
TEST(EncodingTextForms_Tests, ArraysAreReadToTheirEnd) {
    static_assert(from_array<xml_schema, 8> && Constructs<xml_schema, const char*> && Constructs<xml_schema, string>);
    static_assert(!std::is_convertible_v<const char*, xml_schema> && !std::is_convertible_v<string, xml_schema>);
    // the schema's text, and after it a second root element: read past the
    // array, the text is no XML document and the constructor throws
    auto schema = unterminated(R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema"><xs:element name="r" type="xs:int"/></xs:schema>)",
                               "<x/>");
    const string past = string::concat(string_view(schema.text, sizeof schema.text), string_view(schema.after));
    EXPECT_THROW(xml_schema{past}, sgcl::bad_expected_access<error>);
    const xml_schema s(schema.text);
    EXPECT_TRUE(s.validate(string("<r>7</r>")));
    EXPECT_FALSE(s.validate(string("<r>x</r>")));
    // a NUL inside the array ends the text
    const char with_nul[] = "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"r\"/></xs:schema>\0<x/>";
    EXPECT_TRUE(xml_schema(with_nul).validate(string("<r/>")));
    // oid: an array filled to the brim keeps its last arc's last digit, and
    // a NUL ends the text
    static constexpr char brim[] = {'1', '.', '2', '3'};
    static constexpr char cut[] = {'1', '.', '2', '\0', '9'};
    EXPECT_EQ(asn1::oid(brim).to_string(), "1.23");
    EXPECT_EQ(asn1::oid(cut).to_string(), "1.2");
    EXPECT_EQ(asn1::oid("1.2.840.113549").to_string(), "1.2.840.113549");
}

// No key lookup of the documents takes the null pointer: a view takes one in
// C++20 and reads address 0, so each lookup by a text refuses it at compile
// time beside its view form (the module README's rule 5). On 7348e34ea only
// operator[] refused it: json's and toml's contains(nullptr) compiled and
// crashed (SIGSEGV), and every other lookup below compiled (the module
// review's D3, probes p13 and p14). Each line: a view compiles, the null
// pointer does not
#define SGCL_KEY_LOOKUP(D, call)                                                                                          \
    static_assert(std::is_invocable_v<decltype([](D& d, auto k) -> decltype(call, void()) {}), D&, std::string_view>      \
                      && !std::is_invocable_v<decltype([](D& d, auto k) -> decltype(call, void()) {}), D&, std::nullptr_t>, \
                  #D ": " #call)

TEST(EncodingTextForms_Tests, NoKeyLookupTakesTheNullPointer) {
    SGCL_KEY_LOOKUP(const json, d.contains(k));
    SGCL_KEY_LOOKUP(const json, d.erase(k));
    SGCL_KEY_LOOKUP(const json, d.at_path(k));
    SGCL_KEY_LOOKUP(const json, d.set_path(k, json(1)));
    SGCL_KEY_LOOKUP(const json, d.erase_path(k));
    SGCL_KEY_LOOKUP(const json, d[k]);
    SGCL_KEY_LOOKUP(const toml, d.contains(k));
    SGCL_KEY_LOOKUP(const toml, d.erase(k));
    SGCL_KEY_LOOKUP(const toml, d[k]);
    SGCL_KEY_LOOKUP(const plist, d.contains(k));
    SGCL_KEY_LOOKUP(const plist, d.erase(k));
    SGCL_KEY_LOOKUP(const plist, d[k]);
    SGCL_KEY_LOOKUP(const ini, d.contains(k));
    SGCL_KEY_LOOKUP(const ini, d.contains(k, "key"));
    SGCL_KEY_LOOKUP(const ini, d.contains("section", k));
    SGCL_KEY_LOOKUP(const ini, d.get(k, "key"));
    SGCL_KEY_LOOKUP(const ini, d.get("section", k));
    SGCL_KEY_LOOKUP(const ini, d.get(k, "key", string("x")));
    SGCL_KEY_LOOKUP(const ini, d.get("section", k, string("x")));
    SGCL_KEY_LOOKUP(const ini, d.get_int(k, "key"));
    SGCL_KEY_LOOKUP(const ini, d.get_int("section", k));
    SGCL_KEY_LOOKUP(const ini, d.get_int(k, "key", 1));
    SGCL_KEY_LOOKUP(const ini, d.get_int("section", k, 1));
    SGCL_KEY_LOOKUP(const ini, d.get_double(k, "key"));
    SGCL_KEY_LOOKUP(const ini, d.get_double("section", k));
    SGCL_KEY_LOOKUP(const ini, d.get_double(k, "key", 1.0));
    SGCL_KEY_LOOKUP(const ini, d.get_double("section", k, 1.0));
    SGCL_KEY_LOOKUP(const ini, d.get_bool(k, "key"));
    SGCL_KEY_LOOKUP(const ini, d.get_bool("section", k));
    SGCL_KEY_LOOKUP(const ini, d.get_bool(k, "key", true));
    SGCL_KEY_LOOKUP(const ini, d.get_bool("section", k, true));
    SGCL_KEY_LOOKUP(const ini, d.erase(k));
    SGCL_KEY_LOOKUP(const ini, d.erase(k, "key"));
    SGCL_KEY_LOOKUP(const ini, d.erase("section", k));
    SGCL_KEY_LOOKUP(const dotenv, d.contains(k));
    SGCL_KEY_LOOKUP(const dotenv, d.get(k));
    SGCL_KEY_LOOKUP(const dotenv, d.get(k, string("x")));
    SGCL_KEY_LOOKUP(const dotenv, d.get_int(k));
    SGCL_KEY_LOOKUP(const dotenv, d.get_int(k, 1));
    SGCL_KEY_LOOKUP(const dotenv, d.get_double(k));
    SGCL_KEY_LOOKUP(const dotenv, d.get_double(k, 1.0));
    SGCL_KEY_LOOKUP(const dotenv, d.get_bool(k));
    SGCL_KEY_LOOKUP(const dotenv, d.get_bool(k, true));
    SGCL_KEY_LOOKUP(const dotenv, d.erase(k));
    SGCL_KEY_LOOKUP(const csv::row, d[k]);
    SGCL_KEY_LOOKUP(const csv::row, d.get(k, string("x")));
    SGCL_KEY_LOOKUP(const xml, d.attribute(k));
    SGCL_KEY_LOOKUP(const xml, d.attribute(k, string("x")));
    SGCL_KEY_LOOKUP(const xml, d.child(k));
    SGCL_KEY_LOOKUP(const xml, d.erase(k));
    SGCL_KEY_LOOKUP(const xml::token, d.attribute(k));
    SGCL_KEY_LOOKUP(const xml::token, d.attribute(k, string("x")));
    SGCL_KEY_LOOKUP(const xml::token, d.is_start(k));
    SGCL_KEY_LOOKUP(const xml::token, d.is_end(k));
    // a literal and a string reach the view forms as before
    const json j = value_of(json::parse(R"({"a": {"b": 1}})"));
    EXPECT_TRUE(j.contains("a") && j.contains(string("a")) && !j.contains("z"));
    EXPECT_EQ(j.at_path("/a/b")->as_int(), 1);
    EXPECT_FALSE(j.erase("a").contains("a"));
    EXPECT_TRUE(value_of(toml::parse("a = 1")).contains("a"));
    EXPECT_TRUE(value_of(ini::parse("[s]\nk = v\n")).contains("s", "k"));
    EXPECT_TRUE(value_of(dotenv::parse("A=1")).contains("A"));
}
#undef SGCL_KEY_LOOKUP
