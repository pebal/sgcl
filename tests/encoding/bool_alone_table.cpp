//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What json and plist were made of before their constructor of bool took a
// bool alone (DESIGN 1456, item 3) and still are: a literal and a const
// char* make a string, a string a string, an integer of every width an
// integer, nullptr json's null and plist's text of a const char* (the rule
// that a conversion of std::nullptr_t to bool ranks below the others chose
// that constructor before, and the bool alone no longer takes it at all).
// Those rows are the same on both sides of the package (pitfall 15).
//
// A class whose implicit conversion picks bool among the arithmetic and the
// pointer types (std::vector<bool>::reference, std::atomic<bool>, a bitset's
// reference, every shape of tests/common/bool_classes.h) is refused by every
// document (DESIGN 1456): the program writes bool(x). Before the package
// json and plist made a boolean of it, yaml and toml a float (kind floating,
// the value 1.0), and cbor refused it (its float and double constructors
// take its bool alike, an ambiguity). These rows hold on the new code alone;
// the conversions to bool not spelled operator bool (bool&, const bool&,
// const bool) passed round 2's refusal, which asked for that name, and are
// red on its code (8235d59c1). A class whose conversion picks another type,
// or none, makes what the document made of it at the merge base (71b45b4ef,
// each figure printed there by a probe of every shape in every form): an int
// json refused (its double and float alike), plist an integer, yaml and toml
// a float; and so on below. A class converting to a pointer that is no text
// of char made a boolean of json and plist at the merge base and is refused
// since the bool alone (item 3), as the pointer itself is. A class
// converting to a text, a text of the program's, a class derived from the
// document with an operator bool of its own, the document itself and an
// expected of a string go on to their own constructors, on both sides.
#include <tests/common/bool_classes.h>
#include <tests/encoding/common.h>

#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/yaml.h>

#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    template<class T>
    constexpr bool takes_the_others = std::is_constructible_v<T, decltype("text")>
                                   && std::is_constructible_v<T, const char*>
                                   && std::is_constructible_v<T, const string&>
                                   && std::is_constructible_v<T, int>
                                   && std::is_constructible_v<T, int64_t>
                                   && std::is_constructible_v<T, uint64_t>
                                   && std::is_constructible_v<T, std::nullptr_t>
                                   && std::is_constructible_v<T, bool>;

    static_assert(takes_the_others<json>);
    static_assert(takes_the_others<plist>);

    using sgcl_test::a_text;

    template<class T>
    constexpr bool refuses_a_bool_class = !std::is_constructible_v<T, std::vector<bool>::reference>
                                       && !std::is_constructible_v<T, const std::vector<bool>::reference&>
                                       && !std::is_constructible_v<T, std::atomic<bool>&>
                                       && !std::is_constructible_v<T, const std::atomic<bool>&>
                                       && !std::is_constructible_v<T, std::bitset<8>::reference>
                                       && !std::is_convertible_v<std::vector<bool>::reference, T>
                                       && std::is_constructible_v<T, bool>
                                       && std::is_constructible_v<T, a_text>;   // directly: two user conversions do not copy-initialize

    static_assert(std::is_convertible_v<a_text, bool>);   // through its pointer: still no class of bool
    static_assert(refuses_a_bool_class<json>);
    static_assert(refuses_a_bool_class<plist>);
    static_assert(refuses_a_bool_class<yaml>);
    static_assert(refuses_a_bool_class<toml>);
    static_assert(refuses_a_bool_class<cbor>);   // unchanged: its float and double constructors make it ambiguous

    static_assert(sgcl_test::refuses_every_bool_class<json>);
    static_assert(sgcl_test::refuses_every_bool_class<plist>);
    static_assert(sgcl_test::refuses_every_bool_class<yaml>);
    static_assert(sgcl_test::refuses_every_bool_class<toml>);
    static_assert(sgcl_test::refuses_every_bool_class<cbor>);   // by its ambiguity, as before

    static_assert(sgcl_test::keeps_the_routes_of_its_own<json>);
    static_assert(sgcl_test::keeps_the_routes_of_its_own<plist>);
    static_assert(sgcl_test::keeps_the_routes_of_its_own<yaml>);
    static_assert(sgcl_test::keeps_the_routes_of_its_own<toml>);

    // The conversions that pick another type, or none: as at the merge base
    using namespace sgcl_test;
    static_assert(refuses_as_before<json> && refuses_as_before<plist> && refuses_as_before<yaml>
                  && refuses_as_before<toml>);
    static_assert(refuses_a_pointer_class<json> && refuses_a_pointer_class<plist> && refuses_a_pointer_class<yaml>
                  && refuses_a_pointer_class<toml>);

    static_assert(refused_in_every_form<json, int_flag>);   // its double and float take an int alike
    static_assert(refused_in_every_form<json, enum_flag>);
    static_assert(refused_in_every_form<json, long_double_flag>);
    static_assert(refused_in_every_form<json, int_and_double_flag>);
    static_assert(taken_directly<json, double_flag>);

    static_assert(taken_directly<plist, int_flag>);
    static_assert(taken_directly<plist, enum_flag>);   // an int by promotion
    static_assert(refused_in_every_form<plist, long_double_flag>);   // its int, int64_t, uint64_t and double alike
    static_assert(refused_in_every_form<plist, int_and_double_flag>);
    static_assert(taken_directly<plist, double_flag>);

    template<class T>
    constexpr bool takes_a_number_by_its_double = taken_directly<T, int_flag> && taken_directly<T, enum_flag>
                                               && taken_directly<T, long_double_flag>
                                               && taken_directly<T, int_and_double_flag>
                                               && taken_directly<T, double_flag>;

    static_assert(takes_a_number_by_its_double<yaml>);
    static_assert(takes_a_number_by_its_double<toml>);

    // a conversion template to every type: to the document itself, an integer
    template<class T>
    constexpr bool takes_a_conversion_to_itself = std::is_constructible_v<T, any_flag&>
                                               && std::is_constructible_v<T, const any_flag&>
                                               && std::is_constructible_v<T, any_flag>
                                               && std::is_convertible_v<any_flag&, T>
                                               && std::is_convertible_v<any_flag, T>;

    static_assert(takes_a_conversion_to_itself<json> && takes_a_conversion_to_itself<plist>
                  && takes_a_conversion_to_itself<yaml> && takes_a_conversion_to_itself<toml>);

    // An expected of a string converts to the document through its value
    // (its operator bool is explicit, its operator U never bool)
    using text_or_error = expected<string, encoding::error>;
    template<class T>
    constexpr bool takes_an_expected_text = std::is_convertible_v<text_or_error&, T>
                                         && std::is_convertible_v<const text_or_error&, T>
                                         && std::is_convertible_v<text_or_error, T>;

    static_assert(takes_an_expected_text<json>);
    static_assert(takes_an_expected_text<plist>);
    static_assert(takes_an_expected_text<yaml>);
    static_assert(takes_an_expected_text<toml>);
}

TEST(BoolAloneTable, TheRoutesOfTheirOwnMakeWhatTheyMadeBefore) {
    sgcl_test::a_mutable_text m;
    EXPECT_EQ(json(m).as_string(), "converted");
    EXPECT_EQ(plist(m).as_string(), "converted");
    EXPECT_EQ(yaml(m).type(), yaml::kind::string);
    EXPECT_EQ(toml(m).type(), toml::kind::string);
    const sgcl_test::own_text t;
    EXPECT_EQ(json(t).as_string(), "own");
    EXPECT_EQ(plist(t).as_string(), "own");
    EXPECT_EQ(yaml(t).type(), yaml::kind::string);
    EXPECT_EQ(toml(t).type(), toml::kind::string);
    // a class derived from the document is copied as the document, its
    // operator bool not asked
    sgcl_test::derived_mutable_flag<json> dj(7);
    EXPECT_EQ(json(dj).as_int(0), 7);
    sgcl_test::derived_mutable_flag<plist> dp("p");
    EXPECT_EQ(plist(dp).as_string(), "p");
    const sgcl_test::derived_flag<yaml> dy(string("y"));
    EXPECT_EQ(yaml(dy).type(), yaml::kind::string);
    sgcl_test::derived_flag<toml> dt(int64_t(5));
    EXPECT_EQ(toml(dt).type(), toml::kind::integer);
    json j(1.5);
    json copy(j);
    EXPECT_EQ(copy.type(), json::kind::number);
    text_or_error e = string("e");
    json je = e;
    plist pe = e;
    yaml ye = e;
    toml te = e;
    EXPECT_EQ(je.as_string(), "e");
    EXPECT_EQ(pe.as_string(), "e");
    EXPECT_EQ(ye.type(), yaml::kind::string);
    EXPECT_EQ(te.type(), toml::kind::string);
}

TEST(BoolAloneTable, TheOtherConversionsMakeWhatTheMergeBaseMade) {
    using namespace sgcl_test;
    EXPECT_TRUE((makes_in_every_form<json, double_flag>(json::kind::number)));
    EXPECT_FALSE(json(double_flag{}).is_integer());
    EXPECT_TRUE((makes_in_every_form<plist, int_flag>(plist::kind::integer)));
    EXPECT_TRUE((makes_in_every_form<plist, enum_flag>(plist::kind::integer)));
    EXPECT_TRUE((makes_in_every_form<plist, double_flag>(plist::kind::real)));
    EXPECT_TRUE((makes_in_every_form<yaml, int_flag>(yaml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<yaml, enum_flag>(yaml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<yaml, long_double_flag>(yaml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<yaml, int_and_double_flag>(yaml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<yaml, double_flag>(yaml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<toml, int_flag>(toml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<toml, enum_flag>(toml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<toml, long_double_flag>(toml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<toml, int_and_double_flag>(toml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<toml, double_flag>(toml::kind::floating)));
    EXPECT_TRUE((makes_in_every_form<json, any_flag>(json::kind::number)));
    EXPECT_TRUE(json(any_flag{}).is_integer());
    EXPECT_TRUE((makes_in_every_form<plist, any_flag>(plist::kind::integer)));
    EXPECT_TRUE((makes_in_every_form<yaml, any_flag>(yaml::kind::integer)));
    EXPECT_TRUE((makes_in_every_form<toml, any_flag>(toml::kind::integer)));
    any_flag any;
    json j = any;
    toml t = any;
    EXPECT_EQ(j.as_int(0), 1);
    EXPECT_EQ(t.type(), toml::kind::integer);
}

TEST(BoolAloneTable, AClassConvertingToATextMakesAString) {
    const a_text t;
    EXPECT_EQ(json(t).type(), json::kind::string);
    EXPECT_EQ(json(t).as_string(), "converted");
    EXPECT_EQ(plist(t).type(), plist::kind::string);
    EXPECT_EQ(plist(t).as_string(), "converted");
    EXPECT_EQ(yaml(t).type(), yaml::kind::string);
    EXPECT_EQ(toml(t).type(), toml::kind::string);
    EXPECT_EQ(cbor(t).type(), cbor::kind::text);
    // and a bool taken out of such a class by the program is a boolean
    std::vector<bool> flags{true, false};
    EXPECT_EQ(plist(bool(flags[0])).type(), plist::kind::boolean);
    EXPECT_EQ(yaml(bool(flags[1])).type(), yaml::kind::boolean);
    EXPECT_EQ(toml(bool(flags[0])).type(), toml::kind::boolean);
    std::atomic<bool> flag{true};
    EXPECT_EQ(json(bool(flag)).type(), json::kind::boolean);
}

TEST(BoolAloneTable, JsonTakesWhatItTookBefore) {
    const char* p = "pointer";
    EXPECT_EQ(json("text").type(), json::kind::string);
    EXPECT_EQ(json("text").as_string(), "text");
    EXPECT_EQ(json(p).type(), json::kind::string);
    EXPECT_EQ(json(string("s")).type(), json::kind::string);
    EXPECT_EQ(json(0).type(), json::kind::number);
    EXPECT_EQ(json(1).as_int(0), 1);
    EXPECT_EQ(json(int64_t(-2)).as_int(0), -2);
    EXPECT_EQ(json(uint64_t(3)).as_uint(0), 3u);
    EXPECT_EQ(json(nullptr).type(), json::kind::null);
    EXPECT_EQ(json(true).type(), json::kind::boolean);
    EXPECT_EQ(json(false).to_string(), "false");
}

TEST(BoolAloneTable, PlistTakesWhatItTookBefore) {
    const char* p = "pointer";
    EXPECT_EQ(plist("text").type(), plist::kind::string);
    EXPECT_EQ(plist("text").as_string(), "text");
    EXPECT_EQ(plist(p).type(), plist::kind::string);
    EXPECT_EQ(plist(string("s")).type(), plist::kind::string);
    EXPECT_EQ(plist(0).type(), plist::kind::integer);
    EXPECT_EQ(plist(int64_t(-2)).as_int(0), -2);
    EXPECT_EQ(plist(uint64_t(3)).as_uint(0), 3u);
    EXPECT_EQ(plist(nullptr).type(), plist::kind::string);   // its page: the empty string, a plist has no null
    EXPECT_EQ(plist(nullptr).as_string(), "");
    EXPECT_EQ(plist(true).type(), plist::kind::boolean);
    EXPECT_FALSE(plist(false).as_bool(true));
}
