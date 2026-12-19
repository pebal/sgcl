//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fields protobuf has no form for (DESIGN 1653): the encoding guide gives
// a repeated field elements of scalars, strings, bytes and messages, a map
// values of the same, and nothing else, so a list inside a list, a map inside
// a list, either behind an optional or a pointer, as a oneof's alternative or
// as a value form's value has no bytes. Each is refused by the four functions
// alike: encode and to_json by invalid_argument naming the field, the same for
// an empty value as for a full one, decode and from_json by type_mismatch. On
// 5423c4ce3 encode wrote such a field as one byte an element, read from the
// element's object. What has a form stays what it was, and a fixed array, which
// the writers wrote and decode refused, is read: exactly its length, over
// every occurrence. The bytes expected are the encoding guide's, by hand.
#include <tests/encoding/common.h>
#include <tests/expected_access.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

using namespace sgcl::encoding;

namespace pb_forms {
    using sgcl::list;
    using sgcl::map;
    using sgcl::sorted_map;
    using sgcl::sorted_set;
    using sgcl::vector;

    // a message of one field of the type, with one after it
    template<class T>
    struct holds {
        T rows{};
        int32_t after = 0;

        void describe(field_list& f) {
            f.add("rows", rows).number(1);
            f.add("after", after).number(2);
        }
    };

    struct point {
        int32_t x = 5;
        int32_t y = 0;

        void describe(field_list& f) {
            f.add("x", x).number(1);
            f.add("y", y).number(2);
        }

        friend bool operator==(const point&, const point&) = default;
    };

    std::string hex_text(const vector<byte>& v) {
        return std::string(hex::encode(v).as_string_view());
    }

    vector<byte> wire(std::string_view h) {
        const std::vector<byte> b = enc_test::from_hex(h);
        return vector<byte>(b.begin(), b.end());
    }

    // what a call threw, or what it gave
    template<class F>
    std::string said(F f) {
        try {
            return "gave " + f();
        } catch (const std::invalid_argument& e) {
            return std::string("refused: ") + e.what();
        } catch (const std::exception& e) {
            return std::string("threw: ") + e.what();
        }
    }

    template<class M>
    std::string encoded(const M& m) {
        return said([&] { return hex_text(protobuf::encode(m)); });
    }

    template<class M>
    std::string json_of(const M& m) {
        return said([&] { return std::string(protobuf::to_json(m).to_string().as_string_view()); });
    }

    // A field of T refused by the four functions: the writers for an empty
    // value and a full one, naming the field and its message, the readers
    // where the input gives the field an element
    template<class T>
    void refused(const std::string& name, const T& full, const std::string& why, std::string_view bytes, std::string_view text) {
        using M = holds<T>;
        M empty;
        empty.after = 7;
        M m;
        m.rows = full;
        for (const M* x : {&empty, &m}) {
            for (const auto& [call, got] : {std::pair<std::string, std::string>{"encode", encoded(*x)}, {"to_json", json_of(*x)}}) {
                const std::string head = "refused: protobuf::" + call + ": the field \"rows\" of ";
                EXPECT_EQ(got.substr(0, head.size()), head) << name << (x == &m ? ", full" : ", empty") << ": " << got;
                EXPECT_TRUE(got.ends_with(": " + why)) << name << ": " << got;
            }
        }
        auto d = protobuf::decode<M>(wire(bytes));
        ASSERT_FALSE(d.has_value()) << name;
        EXPECT_EQ(d.error().code(), errc::type_mismatch) << name << ": " << d.error().message();
        auto j = protobuf::from_json<M>(json::parse(string(text)).value());
        ASSERT_FALSE(j.has_value()) << name;
        EXPECT_TRUE(j.error().code() == errc::type_mismatch || j.error().code() == errc::unsupported_value) << name << ": " << j.error().message();
        EXPECT_NE(std::string(j.error().message().as_string_view()).find("/rows"), std::string::npos) << name << ": " << j.error().message();
    }

    // A field of T taken by the four: the bytes, the JSON and both read back
    // to what writes them again
    template<class T>
    void taken(const std::string& name, const T& full, std::string_view bytes, std::string_view text) {
        using M = holds<T>;
        M m;
        m.rows = full;
        EXPECT_EQ(encoded(m), "gave " + std::string(bytes)) << name;
        EXPECT_EQ(json_of(m), "gave " + std::string(text)) << name;
        auto d = protobuf::decode<M>(wire(bytes));
        ASSERT_TRUE(d.has_value()) << name << ": " << d.error().message();
        EXPECT_EQ(encoded(*d), "gave " + std::string(bytes)) << name;
        auto j = protobuf::from_json<M>(json::parse(string(text)).value());
        ASSERT_TRUE(j.has_value()) << name << ": " << j.error().message();
        EXPECT_EQ(encoded(*j), "gave " + std::string(bytes)) << name;
    }

    const std::string Inside = "a repeated field inside another";
    const std::string MapInside = "a map inside another field";

    template<class T>
    tracked_ptr<T> pointed(T v) {
        tracked_ptr<T> p = make_tracked<T>();
        *p = v;
        return p;
    }
}

TEST(ProtobufForms, AListInsideAListIsRefusedByAllFour) {
    using namespace pb_forms;
    using ints = vector<int32_t>;
    refused<vector<ints>>("vector of vectors", {{1, 2, 300}, {4}}, Inside, "0a0101", R"({"rows":[[1,2],[4]]})");
    refused<vector<vector<string>>>("vector of vectors of strings", {{"alpha", "beta"}}, Inside, "0a0161", R"({"rows":[["alpha"]]})");
    refused<std::vector<std::vector<std::string>>>("std vector of vectors of strings", {{"alpha", "beta"}}, Inside, "0a0161", R"({"rows":[["alpha"]]})");
    refused<vector<vector<point>>>("vector of vectors of messages", {{point{1, 2}}}, Inside, "0a020801", R"({"rows":[[{"x":1}]]})");
    refused<vector<vector<vector<byte>>>>("vector of vectors of bytes", {{wire("01")}}, Inside, "0a0101", R"({"rows":[["AQ=="]]})");
    refused<vector<vector<ints>>>("three levels", {{{1}}}, Inside, "0a0101", R"({"rows":[[[1]]]})");
    refused<list<ints>>("list of vectors", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<sgcl::deque<ints>>("deque of vectors", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<vector<list<int32_t>>>("vector of lists", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<vector<sorted_set<int32_t>>>("vector of sets", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<sorted_set<ints>>("set of vectors", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<std::list<std::vector<int32_t>>>("std list of vectors", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<std::set<std::vector<int32_t>>>("std set of vectors", {{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<vector<std::array<int32_t, 2>>>("vector of arrays", {{1, 2}}, Inside, "0a0101", R"({"rows":[[1,2]]})");
    refused<std::array<ints, 2>>("array of vectors", {ints{1}, ints{2}}, Inside, "0a01010a0102", R"({"rows":[[1],[2]]})");
    refused<std::array<std::array<int32_t, 2>, 2>>("array of arrays", {{{1, 2}, {3, 4}}}, Inside, "0a01010a0102", R"({"rows":[[1,2],[3,4]]})");
}

TEST(ProtobufForms, AListOrAMapBehindAnotherFieldIsRefusedByAllFour) {
    using namespace pb_forms;
    using ints = vector<int32_t>;
    refused<vector<sorted_map<string, int32_t>>>("vector of maps", {{{"a", 1}}}, MapInside, "0a050a01611001", R"({"rows":[{"a":1}]})");
    refused<sorted_map<string, ints>>("map of vectors", {{"a", {1}}}, Inside, "0a060a0161120101", R"({"rows":{"a":[1]}})");
    refused<map<string, std::array<int32_t, 1>>>("map of arrays", {{"a", {1}}}, Inside, "0a060a0161120101", R"({"rows":{"a":[1]}})");
    refused<map<int32_t, sorted_set<int32_t>>>("map of sets", {{1, {1}}}, Inside, "0a050801120101", R"({"rows":{"1":[1]}})");
    refused<std::map<std::string, std::vector<int32_t>>>("std map of vectors", {{"a", {1}}}, Inside, "0a060a0161120101", R"({"rows":{"a":[1]}})");
    refused<sorted_map<string, sorted_map<string, int32_t>>>("map of maps", {{"a", {{"b", 1}}}}, MapInside, "0a0a0a016112050a01621001", R"({"rows":{"a":{"b":1}}})");
    refused<std::optional<ints>>("optional vector", ints{1}, Inside, "0a0101", R"({"rows":[1]})");
    refused<std::optional<sorted_set<int32_t>>>("optional set", sorted_set<int32_t>{1}, Inside, "0a0101", R"({"rows":[1]})");
    refused<std::optional<std::array<int32_t, 1>>>("optional array", std::array<int32_t, 1>{1}, Inside, "0a0101", R"({"rows":[1]})");
    refused<std::optional<sorted_map<string, int32_t>>>("optional map", sorted_map<string, int32_t>{{"a", 1}}, MapInside, "0a050a01611001", R"({"rows":{"a":1}})");
    refused<tracked_ptr<ints>>("pointer to a vector", pointed(ints{1}), Inside, "0a0101", R"({"rows":[1]})");
    refused<vector<std::optional<ints>>>("vector of optional vectors", {ints{1}}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<vector<tracked_ptr<ints>>>("vector of pointers to vectors", {pointed(ints{1})}, Inside, "0a0101", R"({"rows":[[1]]})");
    refused<map<string, tracked_ptr<ints>>>("map of pointers to vectors", {{"a", pointed(ints{1})}}, Inside, "0a060a0161120101", R"({"rows":{"a":[1]}})");
    refused<std::optional<tracked_ptr<ints>>>("optional pointer to a vector", pointed(ints{1}), Inside, "0a0101", R"({"rows":[1]})");
}

TEST(ProtobufForms, AKindWithNoFormIsRefusedByAllFour) {
    using namespace pb_forms;
    const std::string Pair = "a pair or a tuple, which protobuf has no form for";
    const std::string Json = "a value of its own JSON, which protobuf has no form for";
    const std::string Variant = "a variant that is no oneof()";
    refused<std::pair<int32_t, string>>("pair", {1, "a"}, Pair, "0a0101", R"({"rows":[1,"a"]})");
    refused<std::tuple<int32_t, int32_t>>("tuple", {1, 2}, Pair, "0a0101", R"({"rows":[1,2]})");
    refused<vector<std::pair<int32_t, int32_t>>>("vector of pairs", {{1, 2}}, Pair, "0a0101", R"({"rows":[[1,2]]})");
    refused<json>("json", json(1), Json, "0a0101", R"({"rows":1})");
    refused<vector<json>>("vector of json", {json(1)}, Json, "0a0101", R"({"rows":[1]})");
    refused<sgcl::variant<int64_t, string>>("variant", int64_t(1), Variant, "0a0101", R"({"rows":1})");
    refused<std::optional<sgcl::variant<int64_t, string>>>("optional variant with no oneof()", sgcl::variant<int64_t, string>(int64_t(1)), Variant, "0a0101", R"({"rows":1})");
}

// What the format has a form for, its bytes by hand: elements that are
// bytes, strings and messages one occurrence each, numbers packed
TEST(ProtobufForms, WhatHasAFormStays) {
    using namespace pb_forms;
    taken<vector<int32_t>>("numbers", {1, 2, 300}, "0a040102ac02", R"({"rows":[1,2,300]})");
    taken<vector<string>>("strings", {"a", "bc"}, "0a01610a026263", R"({"rows":["a","bc"]})");
    taken<vector<vector<byte>>>("bytes", {wire("0102"), wire("03")}, "0a0201020a0103", R"({"rows":["AQI=","Aw=="]})");
    taken<vector<std::array<byte, 2>>>("bytes of a fixed size", {{byte(1), byte(2)}}, "0a020102", R"({"rows":["AQI="]})");
    taken<std::optional<vector<byte>>>("optional bytes", wire("01"), "0a0101", R"({"rows":"AQ=="})");
    taken<sorted_map<string, vector<byte>>>("map of bytes", {{"a", wire("01")}}, "0a060a0161120101", R"({"rows":{"a":"AQ=="}})");
    taken<vector<point>>("messages", {{1, 2}, {3, 4}}, "0a04080110020a0408031004", R"({"rows":[{"x":1,"y":2},{"x":3,"y":4}]})");
    taken<list<holds<vector<int32_t>>>>("messages holding lists", {{{1, 2}, 0}}, "0a040a020102", R"({"rows":[{"rows":[1,2]}]})");
    taken<std::optional<std::optional<int32_t>>>("optional of an optional", std::optional<int32_t>(1), "0801", R"({"rows":1})");
}

namespace pb_forms {
    // a oneof of a number, a list and a map
    struct choice {
        std::optional<sgcl::variant<int64_t, vector<int32_t>, sorted_map<string, int32_t>>> v;

        void describe(field_list& f) {
            f.add("v", v).oneof({"vn", "vl", "vm"}, {1, 2, 3});
        }
    };

    // a message with a field that has no form, reached through others
    struct deep {
        holds<vector<point>> fine;
        vector<holds<vector<vector<int32_t>>>> bad;
        vector<vector<int32_t>> unnumbered;

        void describe(field_list& f) {
            f.add("fine", fine).number(1);
            f.add("bad", bad).number(2);
            f.add("unnumbered", unnumbered);
        }
    };

    // described object by object: no default constructor
    struct each_described {
        explicit each_described(int32_t n)
        : rows{{n}} {
        }

        vector<vector<int32_t>> rows;
        bool plain = false;

        void describe(field_list& f) {
            if (!plain) {
                f.add("rows", rows).number(1);
            }
        }
    };

    struct not_oneof {
        std::optional<int32_t> v;

        void describe(field_list& f) {
            f.add("v", v).oneof({"a"}, {1});
        }
    };
}

// A oneof's alternative that is a list: the type of the one set is known,
// so it is refused when it is set, empty or not; the others are written
TEST(ProtobufForms, AOneofsListIsRefusedWhereItIsSet) {
    using namespace pb_forms;
    choice c;
    EXPECT_EQ(encoded(c), "gave ");
    c.v = int64_t(5);
    EXPECT_EQ(encoded(c), "gave 0805");
    EXPECT_EQ(json_of(c), "gave {\"vn\":\"5\"}");
    for (const vector<int32_t>& l : {vector<int32_t>{}, vector<int32_t>{1, 2}}) {
        c.v = l;
        EXPECT_EQ(encoded(c).substr(0, 47), "refused: protobuf::encode: the field \"vl\" of pb");
        EXPECT_TRUE(encoded(c).ends_with(": " + Inside)) << encoded(c);
        EXPECT_TRUE(json_of(c).ends_with("the field \"vl\" of pb_forms::choice: " + Inside)) << json_of(c);
    }
    c.v = sorted_map<string, int32_t>{{"a", 1}};
    EXPECT_TRUE(encoded(c).ends_with("the field \"vm\" of pb_forms::choice: " + MapInside)) << encoded(c);
    EXPECT_TRUE(json_of(c).ends_with("the field \"vm\" of pb_forms::choice: " + MapInside)) << json_of(c);
    EXPECT_EQ(error_of(protobuf::decode<choice>(wire("12020102"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(protobuf::decode<choice>(wire("1a050a01611001"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(protobuf::from_json<choice>(json::parse(string(R"({"vl":[1,2]})")).value())).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(protobuf::from_json<choice>(json::parse(string(R"({"vm":{"a":1}})")).value())).code(), errc::type_mismatch);
    const std::string no = encoded(not_oneof{});
    EXPECT_TRUE(no.ends_with("oneof() of a field that is no optional<variant>")) << no;
}

// A message is looked at by its type when it is written: one that is met is
// refused wherever it lies, one that is not (an empty list of it) is none of
// the call's; a field with no number is none of protobuf's
TEST(ProtobufForms, AMessageIsLookedAtWhereItIsMet) {
    using namespace pb_forms;
    deep d;
    d.fine.rows = {{1, 2}};
    d.unnumbered = {{1}};
    EXPECT_EQ(encoded(d), "gave 0a060a0408011002");
    EXPECT_EQ(json_of(d), R"(gave {"fine":{"rows":[{"x":1,"y":2}]}})");
    d.bad.push_back({});
    for (int i = 0; i < 3; ++i) {   // the answer is the type's, at every call
        EXPECT_TRUE(encoded(d).ends_with(": " + Inside)) << encoded(d);
        EXPECT_TRUE(json_of(d).ends_with(": " + Inside)) << json_of(d);
    }
    each_described e(1);
    EXPECT_TRUE(encoded(e).ends_with("the field \"rows\" of pb_forms::each_described: " + Inside)) << encoded(e);
    EXPECT_TRUE(json_of(e).ends_with("the field \"rows\" of pb_forms::each_described: " + Inside)) << json_of(e);
    e.plain = true;
    EXPECT_EQ(encoded(e), "gave ");
    EXPECT_EQ(json_of(e), "gave {}");
}

// Under a view: the types the getters and the value forms give decide, not
// the members'
TEST(ProtobufForms, AViewsFormsDecide) {
    using namespace pb_forms;
    using table = holds<vector<vector<int32_t>>>;
    table t;
    t.rows = {{1, 2}, {3}};
    auto enc = [](const auto& m, const auto& v) { return said([&] { return hex_text(protobuf::encode(m, v)); }); };
    auto jsn = [](const auto& m, const auto& v) { return said([&] { return std::string(protobuf::to_json(m, v).to_string().as_string_view()); }); };
    // a getter that gives a list, one that gives a list of lists
    const mapper_view<table> flat({{"rows", [](const table& x) { return x.rows[0]; }, {.number = 1}}});
    EXPECT_EQ(enc(t, flat), "gave 0a020102");
    const mapper_view<table> nested({{"rows", [](const table& x) { return x.rows; }, {.number = 1}}});
    EXPECT_TRUE(enc(t, nested).ends_with("the field \"rows\" of " + std::string("pb_forms::holds<sgcl::vector<sgcl::vector<int>>>: ") + Inside)) << enc(t, nested);
    EXPECT_TRUE(jsn(t, nested).ends_with(Inside)) << jsn(t, nested);
    // a message whose view gives a list in its place: an element, a member
    const mapper_view<point> as_list([](const point& p) { return vector<int32_t>{p.x, p.y}; });
    holds<vector<point>> ps;
    EXPECT_TRUE(enc(ps, mapper_view<holds<vector<point>>>({{"rows", &holds<vector<point>>::rows, as_list, {.number = 1}}})).ends_with(Inside));
    EXPECT_TRUE(jsn(ps, mapper_view<holds<vector<point>>>({{"rows", &holds<vector<point>>::rows, as_list, {.number = 1}}})).ends_with(Inside));
    holds<point> p;
    EXPECT_TRUE(enc(p, mapper_view<holds<point>>({{"rows", &holds<point>::rows, as_list, {.number = 1}}})).ends_with(Inside));
    EXPECT_TRUE(jsn(p, mapper_view<holds<point>>({{"rows", &holds<point>::rows, as_list, {.number = 1}}})).ends_with(Inside));
    // the call's own message given as a list
    EXPECT_EQ(jsn(point{1, 2}, as_list), "refused: protobuf::to_json: the value form of pb_forms::point: " + Inside);
    // a number whose form gives a list
    const mapper_view<int32_t> spread([](const int32_t& n) { return vector<int32_t>(size_t(n)); });
    holds<vector<int32_t>> ns;
    EXPECT_TRUE(enc(ns, mapper_view<holds<vector<int32_t>>>({{"rows", &holds<vector<int32_t>>::rows, spread, {.number = 1}}})).ends_with(Inside));
    EXPECT_TRUE(jsn(ns, mapper_view<holds<vector<int32_t>>>({{"rows", &holds<vector<int32_t>>::rows, spread, {.number = 1}}})).ends_with(Inside));
}

// A fixed array is a repeated field of exactly its length: numbers packed,
// the rest one occurrence each
TEST(ProtobufForms, AFixedArrayIsReadBack) {
    using namespace pb_forms;
    taken<std::array<int32_t, 3>>("numbers", {1, 2, 300}, "0a040102ac02", R"({"rows":[1,2,300]})");
    taken<sgcl::array<int32_t, 3>>("numbers, the library's", {1, 2, 300}, "0a040102ac02", R"({"rows":[1,2,300]})");
    taken<std::array<int32_t, 2>>("zeros", {0, 0}, "0a020000", R"({"rows":[0,0]})");
    taken<std::array<float, 2>>("floats", {1, 2}, "0a080000803f00000040", R"({"rows":[1,2]})");
    taken<std::array<double, 1>>("doubles", {1}, "0a08000000000000f03f", R"({"rows":[1]})");
    taken<std::array<string, 2>>("strings", {"a", ""}, "0a01610a00", R"({"rows":["a",""]})");
    taken<std::array<vector<byte>, 2>>("bytes", {wire("01"), wire("")}, "0a01010a00", R"({"rows":["AQ==",""]})");
    // y absent is 0; x of the second 0, written by no field, and read as the
    // type's default, 5, as an element of a vector is
    taken<std::array<point, 2>>("messages", {point{1, 2}, point{3, 0}}, "0a04080110020a020803", R"({"rows":[{"x":1,"y":2},{"x":3}]})");
    taken<std::array<tracked_ptr<point>, 2>>("pointers to messages", {pointed(point{1, 2}), pointed(point{3, 4})}, "0a04080110020a0408031004",
                                             R"({"rows":[{"x":1,"y":2},{"x":3,"y":4}]})");
    taken<vector<holds<std::array<int32_t, 2>>>>("messages holding arrays", {{{1, 2}, 0}, {{3, 4}, 9}}, "0a040a0201020a060a0203041009",
                                                 R"({"rows":[{"rows":[1,2]},{"rows":[3,4],"after":9}]})");
}

TEST(ProtobufForms, AFixedArrayTakesExactlyItsLength) {
    using namespace pb_forms;
    using three = holds<std::array<int32_t, 3>>;
    auto rows = [](std::string_view h) { return value_of(protobuf::decode<three>(wire(h))).rows; };
    const std::array<int32_t, 3> want = {1, 2, 300};
    EXPECT_EQ(rows("08010802" "08ac02"), want);           // an occurrence each
    EXPECT_EQ(rows("0a020102" "1007" "08ac02"), want);    // packed and not, another field between
    EXPECT_EQ(rows("0a00" "0a040102ac02" "0a00"), want);  // blocks of none beside
    EXPECT_EQ(rows("1007"), (std::array<int32_t, 3>{}));  // absent: what it holds
    for (std::string_view h : {"0a020102", "0a0401020304", "0801", "0801080208030804", "0a00", "0a0301020308" "04"}) {
        auto r = protobuf::decode<three>(wire(h));
        ASSERT_FALSE(r.has_value()) << h;
        EXPECT_EQ(r.error().code(), errc::type_mismatch) << h;
        EXPECT_EQ(std::string(r.error().message().as_string_view()), "offset 0 /rows: an array of another length than the field's") << h;
    }
    // fixed64 elements: a block cut short, a block of another wire type
    using two = holds<std::array<double, 2>>;
    EXPECT_EQ(error_of(protobuf::decode<two>(wire("0a0c000000000000f03f00000000"))).code(), errc::unexpected_end);
    EXPECT_EQ(error_of(protobuf::decode<two>(wire("08010801"))).code(), errc::type_mismatch);
    // a varint past ten bytes is none of the length's
    EXPECT_FALSE(protobuf::decode<three>(wire("0a0e" "0102" "ffffffffffffffffffffff01")).has_value());
    // messages, one fewer, one more
    using points = holds<std::array<point, 2>>;
    EXPECT_EQ(error_of(protobuf::decode<points>(wire("0a020801"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(protobuf::decode<points>(wire("0a0208010a0208010a020801"))).code(), errc::type_mismatch);
    // an array of no element
    using none = holds<std::array<int32_t, 0>>;
    EXPECT_TRUE(protobuf::decode<none>(wire("0a00")).has_value());
    EXPECT_FALSE(protobuf::decode<none>(wire("0801")).has_value());
}

// The count of a packed block's varints, about the size of its steps: N read
// back, N - 1 and N + 1 refused, of elements of one, two and ten bytes
template<size_t N>
void counted_varints() {
    using namespace pb_forms;
    for (int32_t v : {1, 200, -1}) {
        holds<vector<int32_t>> l;
        l.rows = vector<int32_t>(N, v);
        const auto bytes = protobuf::encode(l);
        const auto read = protobuf::decode<holds<std::array<int32_t, N>>>(bytes);
        ASSERT_TRUE(read.has_value()) << N << " of " << v;
        EXPECT_TRUE(std::all_of(read->rows.begin(), read->rows.end(), [&](int32_t x) { return x == v; })) << N << " of " << v;
        EXPECT_EQ(error_of(protobuf::decode<holds<std::array<int32_t, N - 1>>>(bytes)).code(), errc::type_mismatch) << N << " of " << v;
        EXPECT_EQ(error_of(protobuf::decode<holds<std::array<int32_t, N + 1>>>(bytes)).code(), errc::type_mismatch) << N << " of " << v;
    }
}

TEST(ProtobufForms, AFixedArraysVarintsCounted) {
    counted_varints<2>();
    counted_varints<24>();
    counted_varints<239>();
    counted_varints<240>();
    counted_varints<241>();
    counted_varints<255>();
    counted_varints<256>();
    counted_varints<480>();
    counted_varints<1000>();
}

// A merge: the elements read in the place of those held; a message given
// twice in one input is read of the bytes of both, so its array has twice its
// length; an input of another length leaves the array as it was
TEST(ProtobufForms, AMergeReplacesAFixedArray) {
    using namespace pb_forms;
    holds<std::array<int32_t, 3>> m{{7, 8, 9}, 0};
    ASSERT_TRUE(protobuf::merge(m, wire("0a040102ac02")).has_value());
    EXPECT_EQ(m.rows, (std::array<int32_t, 3>{1, 2, 300}));
    ASSERT_TRUE(protobuf::merge(m, wire("1004")).has_value());
    EXPECT_EQ(m.rows, (std::array<int32_t, 3>{1, 2, 300}));
    EXPECT_FALSE(protobuf::merge(m, wire("0a0405060708")).has_value());
    EXPECT_EQ(m.rows, (std::array<int32_t, 3>{1, 2, 300}));
    holds<std::array<point, 2>> p{{point{7, 7}, point{8, 8}}, 0};
    ASSERT_TRUE(protobuf::merge(p, wire("0a0208010a021002")).has_value());
    EXPECT_EQ(p.rows, (std::array<point, 2>{point{1, 0}, point{5, 2}}));   // each from its type's default
    using outer = holds<holds<std::array<int32_t, 2>>>;
    EXPECT_TRUE(protobuf::decode<outer>(wire("0a040a020102")).has_value());
    EXPECT_EQ(error_of(protobuf::decode<outer>(wire("0a040a020102" "0a040a020304"))).code(), errc::type_mismatch);
    // an old element holding one is read back
    holds<vector<holds<std::array<int32_t, 2>>>> l;
    l.rows = {{{1, 2}, 0}, {{3, 4}, 0}};
    ASSERT_TRUE(protobuf::merge(l, wire("0a040a020506")).has_value());
    ASSERT_EQ(l.rows.size(), 3u);
    EXPECT_EQ(l.rows[0].rows, (std::array<int32_t, 2>{1, 2}));
    EXPECT_EQ(l.rows[2].rows, (std::array<int32_t, 2>{5, 6}));
}

namespace pb_forms {
    // the program's text whose from_text empties the optional that holds the
    // array being read
    void (*on_text)() = nullptr;

    struct word {
        std::string t;

        string to_text() const {
            return string(std::string_view(t));
        }
        static optional<word> from_text(const string& s) {
            if (on_text) {
                void (*f)() = on_text;
                on_text = nullptr;
                f();
            }
            return word{s.str()};
        }
    };

    using words = holds<std::optional<holds<std::array<word, 2>>>>;
    words* open_words = nullptr;

    // an element whose setter empties it
    using shapes = holds<std::optional<holds<std::array<point, 2>>>>;
    shapes* open_shapes = nullptr;

    // an element whose assignment, which clears the old one, empties it
    struct leaver {
        int32_t n = 0;

        leaver() = default;
        leaver(const leaver&) = default;
        leaver& operator=(const leaver& o) {
            n = o.n;
            if (on_text) {
                void (*f)() = on_text;
                on_text = nullptr;
                f();
            }
            return *this;
        }

        void describe(field_list& f) {
            f.add("n", n).number(1);
        }
    };

    using leavers = holds<std::optional<holds<std::array<leaver, 2>>>>;
    leavers* open_leavers = nullptr;
}

// Each element begun from its type's default, as a vector's new element is:
// a pointer's object is its own again (two elements led to one), and what a
// setter leaves alone is no more what the element held
TEST(ProtobufForms, AMergeBeginsEachElementAnew) {
    using namespace pb_forms;
    using numbers = holds<std::array<tracked_ptr<int32_t>, 2>>;
    const tracked_ptr<int32_t> shared = make_tracked<int32_t>(7);
    numbers m{{shared, shared}, 0};
    ASSERT_TRUE(protobuf::merge(m, wire("08010802")).has_value());
    EXPECT_EQ(*m.rows[0], 1);
    EXPECT_EQ(*m.rows[1], 2);
    EXPECT_EQ(*shared, 7);   // the program's: not written into
    using maybe = holds<std::array<optional<tracked_ptr<int32_t>>, 2>>;
    maybe o{{shared, shared}, 0};
    ASSERT_TRUE(protobuf::merge(o, wire("08010802")).has_value());
    EXPECT_EQ(**o.rows[0] * 10 + **o.rows[1], 12);
    EXPECT_EQ(*shared, 7);
    using points = holds<std::array<point, 2>>;
    const mapper<point> only_x([](point& p, int32_t v) { p.x = v; }, [](const point& p) { return p.x; });
    const mapper<points> view({{"rows", &points::rows, &points::rows, only_x, {.number = 1}}});
    for (const char* in : {"0a020304", "08030804"}) {
        points a{{point{1, 9}, point{2, 9}}, 0};
        ASSERT_TRUE(protobuf::merge(a, wire(in), view).has_value()) << in;
        EXPECT_EQ(a.rows[0].x * 10 + a.rows[1].x, 34) << in;
        EXPECT_EQ(a.rows[0].y, point().y) << in;
        EXPECT_EQ(a.rows[1].y, point().y) << in;
    }
}

// The program's code run by an element that lets go of what holds the
// array: std::logic_error, nothing written into what is gone
TEST(ProtobufForms, AFixedArrayGoneWhileItIsRead) {
    using namespace pb_forms;
    words w;
    open_words = &w;
    on_text = [] { open_words->rows.reset(); };
    EXPECT_THROW((void)protobuf::merge(w, wire("0a060a01610a0162")), std::logic_error);
    ASSERT_TRUE(protobuf::merge(w, wire("0a060a01610a0162")).has_value());
    EXPECT_EQ(w.rows->rows[1].t, "b");
    shapes s;
    open_shapes = &s;
    static bool armed;   // the setter's state: the lambda captures nothing
    armed = true;        // each run of the test arms it (a repeated pass runs it again)
    const mapper<point> m({{"x", [](point& p, int32_t x) {
                                if (armed) {
                                    armed = false;
                                    open_shapes->rows.reset();
                                } else {
                                    p.x = x;
                                }
                            }, &point::x, {.number = 1}}});
    using inner = holds<std::array<point, 2>>;
    const mapper<inner> mi({{"rows", &inner::rows, &inner::rows, m, {.number = 1}}});
    const mapper<shapes> ms({{"rows", &shapes::rows, &shapes::rows, mi, {.number = 1}}});
    EXPECT_THROW((void)protobuf::merge(s, wire("0a080a0208010a020802"), ms), std::logic_error);
    ASSERT_TRUE(protobuf::merge(s, wire("0a080a0208010a020802"), ms).has_value());
    EXPECT_EQ(s.rows->rows[1].x, 2);
    leavers l;
    l.rows.emplace();
    open_leavers = &l;
    on_text = [] { open_leavers->rows.reset(); };
    EXPECT_THROW((void)protobuf::merge(l, wire("0a080a0208010a020802")), std::logic_error);
    EXPECT_EQ(on_text, nullptr);
    ASSERT_TRUE(protobuf::merge(l, wire("0a080a0208010a020802")).has_value());
    EXPECT_EQ(l.rows->rows[1].n, 2);
}
