//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Typed JSON (E4): the types of the program described by describe(), both
// ways — every kind a field may have, the options, the errors with their
// paths, the two doors (to_json, to_text), the reader and the writer of
// typed values, and the text against Go's Marshal of the same structure.
#include <tests/encoding/json_common.h>
#include <sgcl/immutable/immutable.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/variant.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <tests/encoding/document_values.h>
#include <tests/encoding/held_while_written.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace json_test;
using sgcl::encoding::errc;
using sgcl::field_list;
using sgcl::string;

namespace typed {
    enum class color { red, green, blue };
    enum class level : uint8_t { low = 1, high = 2 };

    // a text of its own: to_text and from_text
    struct code {
        int a = 0, b = 0;
        string to_text() const {
            return string(std::to_string(a) + "-" + std::to_string(b));
        }
        static sgcl::optional<code> from_text(const string& t) {
            auto dash = t.as_string_view().find('-');
            if (dash == std::string_view::npos) {
                return sgcl::nullopt;
            }
            auto a = sgcl::parse<int>(t.as_string_view().substr(0, dash));
            auto b = sgcl::parse<int>(t.as_string_view().substr(dash + 1));
            if (!a || !b) {
                return sgcl::nullopt;
            }
            return code{*a, *b};
        }
        friend bool operator==(const code&, const code&) = default;
        friend bool operator<(const code& x, const code& y) {
            return x.a < y.a || (x.a == y.a && x.b < y.b);
        }
    };

    // JSON of its own: [x, y]
    struct point {
        double x = 0, y = 0;
        json to_json() const {
            return json::array({x, y});
        }
        static sgcl::optional<point> from_json(const json& j) {
            if (j.size() != 2 || !exact_double(j[0]) || !exact_double(j[1])) {
                return sgcl::nullopt;
            }
            return point{*exact_double(j[0]), *exact_double(j[1])};
        }
        friend bool operator==(const point&, const point&) = default;
    };

    struct address {
        string city;
        std::string street;
        void describe(field_list& f) {
            f.add("city", city);
            f.add("street", street);
        }
        friend bool operator==(const address&, const address&) = default;
    };

    struct base {
        int64_t id = 0;
        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    struct circle {
        double r = 0;
        void describe(field_list& f) {
            f.add("r", r);
        }
        friend bool operator==(const circle&, const circle&) = default;
    };

    struct square {
        double side = 0;
        void describe(field_list& f) {
            f.add("side", side);
        }
        friend bool operator==(const square&, const square&) = default;
    };

    // every kind a field may have
    struct everything : base {
        bool flag = false;
        int8_t i8 = 0;
        uint8_t u8 = 0;
        int16_t i16 = 0;
        uint32_t u32 = 0;
        int64_t i64 = 0;
        uint64_t u64 = 0;
        float f = 0;
        double d = 0;
        string s;
        std::string ss;
        json raw;
        sgcl::optional<int> maybe;
        sgcl::tracked_ptr<address> where;
        sgcl::vector<string> v;
        sgcl::array<int, 3> a{};
        std::array<int, 2> sa{};
        sgcl::dynamic_array<int> da;
        sgcl::deque<int> dq;
        sgcl::list<string> ls;
        sgcl::immutable::vector<int> iv;
        sgcl::immutable::list<int> il;
        sgcl::map<string, int> m;
        sgcl::map<int, string> mi;
        sgcl::sorted_map<string, double> sm;
        sgcl::ordered_map<string, int> om;
        sgcl::immutable::map<string, int> im;
        sgcl::set<int> st;
        sgcl::sorted_set<string> sst;
        sgcl::immutable::set<int> ist;
        std::pair<int, string> pr;
        std::tuple<bool, double, string> tp;
        sgcl::variant<circle, square> shape;
        color c = color::red;
        level lv = level::low;
        code cd;
        point pt;
        sgcl::sorted_map<code, int> by_code;
        address home;
        std::vector<int> stdv;
        std::map<std::string, int> stdm;
        void describe(field_list& f) {
            base::describe(f);
            f.add("flag", flag);
            f.add("i8", i8);
            f.add("u8", u8);
            f.add("i16", i16);
            f.add("u32", u32);
            f.add("i64", i64);
            f.add("u64", u64);
            f.add("f", this->f);
            f.add("d", d);
            f.add("s", s);
            f.add("ss", ss);
            f.add("raw", raw);
            f.add("maybe", maybe);
            f.add("where", where);
            f.add("v", v);
            f.add("a", a);
            f.add("sa", sa);
            f.add("da", da);
            f.add("dq", dq);
            f.add("ls", ls);
            f.add("iv", iv);
            f.add("il", il);
            f.add("m", m);
            f.add("mi", mi);
            f.add("sm", sm);
            f.add("om", om);
            f.add("im", im);
            f.add("st", st);
            f.add("sst", sst);
            f.add("ist", ist);
            f.add("pr", pr);
            f.add("tp", tp);
            f.add("shape", shape).tagged("type", {"circle", "square"});
            f.add("c", c).names({"red", "green", "blue"});
            f.add("lv", lv);
            f.add("cd", cd);
            f.add("pt", pt);
            f.add("by_code", by_code);
            f.add("home", home);
            f.add("stdv", stdv);
            f.add("stdm", stdm);
        }
    };

    struct node {
        int value = 0;
        sgcl::tracked_ptr<node> next;
        void describe(field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    struct person {
        string name;
        int age = 0;
        sgcl::optional<address> home;
        sgcl::tracked_ptr<person> manager;
        void describe(field_list& f) {
            f.add("name", name).required();
            f.add("age", age);
            f.add("home", home);
            f.add("manager", manager);
        }
    };

    struct empties {
        int i = 0;
        bool b = false;
        double d = 0;
        string s;
        sgcl::vector<int> v;
        sgcl::optional<int> o;
        sgcl::tracked_ptr<address> p;
        sgcl::map<string, int> m;
        address rec;   // empty when it compares equal to its default
        void describe(field_list& f) {
            f.add("i", i).omit_empty();
            f.add("b", b).omit_empty();
            f.add("d", d).omit_empty();
            f.add("s", s).omit_empty();
            f.add("v", v).omit_empty();
            f.add("o", o).omit_empty();
            f.add("p", p).omit_empty();
            f.add("m", m).omit_empty();
            f.add("rec", rec).omit_empty();
        }
    };

    // Enumerations with an == of their own: one that says the contrary of
    // the values, one that throws
    enum class contrary : uint8_t { none, some };
    inline bool operator==(contrary a, contrary b) noexcept {
        return uint8_t(a) != uint8_t(b);
    }
    enum class refusing : int16_t { none, some = -1 };
    inline bool operator==(refusing, refusing) {
        throw std::runtime_error("no comparison");
    }

    struct own_equalities {
        contrary c = contrary::none;
        refusing r = refusing::none;
        void describe(field_list& f) {
            f.add("c", c).omit_empty();
            f.add("r", r).omit_empty();
        }
    };

    struct quoted {
        int64_t n = 0;
        double d = 0;
        bool b = false;
        sgcl::optional<uint16_t> o;
        void describe(field_list& f) {
            f.add("n", n).quoted();
            f.add("d", d).quoted();
            f.add("b", b).quoted();
            f.add("o", o).quoted();
        }
    };

    // a type of another library, described by a free function
    namespace other {
        struct vec2 {
            float x = 0, y = 0;
        };
        inline void describe(field_list& f, vec2& v) {
            f.add("x", v.x);
            f.add("y", v.y);
        }
    }

    // the structure Go marshals in tools/json_oracle.go (goRecord)
    struct go_record {
        string name;
        int32_t count = 0;
        float ratio = 0;
        double big = 0;
        sgcl::vector<int64_t> list;
        sgcl::map<string, int> scores;
        sgcl::map<int, string> by_number;
        sgcl::optional<string> nothing;
        sgcl::vector<float> floats;
        bool ok = false;
        void describe(field_list& f) {
            f.add("name", name);
            f.add("count", count);
            f.add("ratio", ratio);
            f.add("big", big);
            f.add("list", list);
            f.add("scores", scores);
            f.add("by_number", by_number);
            f.add("nothing", nothing);
            f.add("floats", floats);
            f.add("ok", ok);
        }
    };
}

using namespace typed;

namespace {
    everything sample() {
        everything e;
        e.id = 42;
        e.flag = true;
        e.i8 = -128;
        e.u8 = 255;
        e.i16 = -300;
        e.u32 = 4000000000u;
        e.i64 = INT64_MIN;
        e.u64 = UINT64_MAX;
        e.f = 0.1f;
        e.d = 1e21;
        e.s = "zażółć \"gęślą\"\n";
        e.ss = "std";
        e.raw = json::parse(text(R"({"any": [1, "two", null]})")).value();
        e.maybe = 7;
        e.where = sgcl::make_tracked<address>(address{"Kraków", "Floriańska"});
        e.v = {"x", "y"};
        e.a = {1, 2, 3};
        e.sa = {4, 5};
        e.da = sgcl::dynamic_array<int>{6, 7};
        e.dq = {8};
        e.ls = {"l1", "l2"};
        e.iv = e.iv.push_back(9).push_back(10);
        e.il = e.il.push_front(12).push_front(11);
        e.m = {{"one", 1}, {"two", 2}, {"three", 3}};
        e.mi = {{10, "ten"}, {9, "nine"}};
        e.sm = {{"b", 2.5}, {"a", 1.5}};
        e.om = {{"z", 1}, {"a", 2}};
        e.im = e.im.insert("k", 1).insert("j", 2);
        e.st = {3, 1, 2};
        e.sst = {"b", "a"};
        e.ist = e.ist.insert(5).insert(4);
        e.pr = {1, "one"};
        e.tp = {true, 2.5, "t"};
        e.shape = square{3};
        e.c = color::blue;
        e.lv = level::high;
        e.cd = code{1, 2};
        e.pt = point{1.5, -2};
        e.by_code = {{code{3, 4}, 34}};
        e.home = address{"Gdańsk", "Długa"};
        e.stdv = {1, 2};
        e.stdm = {{"k", 1}};
        return e;
    }
}

// Every kind both ways: written, read back, written again the same; the
// text names the order a hash map has none of (sorted)
TEST(JsonTyped_Tests, EveryKindBothWays) {
    auto e = sample();
    auto t = json::stringify(e);
    ASSERT_TRUE(t) << t.error().message();
    EXPECT_EQ(t->as_string_view(),
        R"({"id":42,"flag":true,"i8":-128,"u8":255,"i16":-300,"u32":4000000000,"i64":-9223372036854775808,"u64":18446744073709551615,)"
        R"("f":0.1,"d":1e+21,"s":"zażółć \"gęślą\"\n","ss":"std","raw":{"any":[1,"two",null]},"maybe":7,"where":{"city":"Kraków","street":"Floriańska"},)"
        R"("v":["x","y"],"a":[1,2,3],"sa":[4,5],"da":[6,7],"dq":[8],"ls":["l1","l2"],"iv":[9,10],"il":[11,12],)"
        R"("m":{"one":1,"three":3,"two":2},"mi":{"10":"ten","9":"nine"},"sm":{"a":1.5,"b":2.5},"om":{"z":1,"a":2},"im":{"j":2,"k":1},)"
        R"("st":[1,2,3],"sst":["a","b"],"ist":[4,5],"pr":[1,"one"],"tp":[true,2.5,"t"],"shape":{"type":"square","side":3},)"
        R"("c":"blue","lv":2,"cd":"1-2","pt":[1.5,-2],"by_code":{"3-4":34},"home":{"city":"Gdańsk","street":"Długa"},"stdv":[1,2],"stdm":{"k":1}})");
    auto back = json::parse<everything>(*t);
    ASSERT_TRUE(back) << back.error().message();
    auto again = json::stringify(*back);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->as_string_view(), t->as_string_view());
    EXPECT_EQ(back->where->city, sgcl::string("Kraków"));
    EXPECT_EQ(back->f, 0.1f);
    EXPECT_EQ(back->u64, UINT64_MAX);
    EXPECT_EQ(back->i64, INT64_MIN);
    EXPECT_EQ(std::get<square>(std::variant<circle, square>(square{3})).side, 3.0);
    EXPECT_EQ(back->shape.index(), 1u);
    EXPECT_EQ(back->c, color::blue);
    EXPECT_EQ(back->lv, level::high);
    EXPECT_EQ(back->cd, (code{1, 2}));
    EXPECT_EQ(back->pt, (point{1.5, -2}));
    EXPECT_EQ(back->by_code.at(code{3, 4}), 34);
    EXPECT_EQ(exact_string(back->raw["any"][1]), sgcl::string("two"));
    // the same through a tree
    auto tree = json::parse(*t).value();
    auto viatree = tree.as<everything>();
    ASSERT_TRUE(viatree) << viatree.error().message();
    EXPECT_EQ(value_of(json::stringify(*viatree)).as_string_view(), t->as_string_view());
    // pretty
    auto p = json::stringify(address{"A", "B"}, json::pretty);
    ASSERT_TRUE(p);
    EXPECT_EQ(p->as_string_view(), "{\n  \"city\": \"A\",\n  \"street\": \"B\"\n}");
    // a type of another library
    auto v = json::parse<other::vec2>(text(R"({"x": 1.5, "y": 2})")).value();
    EXPECT_EQ(v.y, 2.0f);
    EXPECT_EQ(value_of(json::stringify(v)).as_string_view(), R"({"x":1.5,"y":2})");
    // values that are not records
    EXPECT_EQ(value_of(json::stringify(sgcl::vector<int>{1, 2})).as_string_view(), "[1,2]");
    using by_name = sgcl::map<string, sgcl::vector<int>>;
    EXPECT_EQ(value_of(json::parse<by_name>(text(R"({"a": [1], "b": []})"))).at("a")[0], 1);
    EXPECT_EQ(value_of(json::stringify(3)).as_string_view(), "3");
    EXPECT_EQ(json::parse<double>(text("2.5")), 2.5);
}

// The text of a structure as Go's json.Marshal writes the same one: the
// order of the fields, the map keys sorted, a float32 with its own digits
TEST(JsonTyped_Tests, WrittenAsGoWritesIt) {
    go_record r;
    r.name = "record";
    r.count = -7;
    r.ratio = 0.3f;
    r.big = 12345678901234567890.0;
    r.list = {1, -2, 3};
    r.scores = {{"zeta", 1}, {"alpha", 2}, {"mid", 3}};
    r.by_number = {{10, "ten"}, {2, "two"}, {33, "thirty-three"}};
    r.floats = {1.1f, 16777216.0f, 3.4028235e38f, 1e-45f};
    r.ok = true;
    EXPECT_EQ(value_of(json::stringify(r)).as_string_view(), json_oracle::go_record_compact);
    EXPECT_EQ(value_of(json::stringify(r, json::pretty)).as_string_view(), json_oracle::go_record_indented);
}

namespace {
    // A name in a character array longer than the name: measured to its
    // NUL, not taken as the array's length as a literal is
    struct named_by_buffer {
        int64_t id = 5;
        bool on = true;
        void describe(field_list& f) {
            static const char key[16] = "id";
            f.add(key, id);
            f.add("on", on);
        }
    };
}

TEST(JsonTyped_Tests, FieldNamesFromArrays) {
    EXPECT_EQ(value_of(json::stringify(named_by_buffer())).as_string_view(), std::string_view(R"({"id":5,"on":true})"));
    auto back = json::parse<named_by_buffer>(sgcl::string(R"({"id":9,"on":false})"));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->id, 9);
    EXPECT_FALSE(back->on);
}

// Where it failed, as a path, and what
TEST(JsonTyped_Tests, ErrorsAndPaths) {
    struct Case { std::string_view text; errc code; std::string_view message; };
    const Case cases[] = {
        {R"({"name": "a", "manager": {"name": "b", "manager": {"name": "c", "age": "x"}}})", errc::type_mismatch, "1:72 /manager/manager/age: expected an integer, found a string"},
        {R"({"name": "a", "home": {"city": 5}})", errc::type_mismatch, "1:32 /home/city: expected a string, found a number"},
        {R"({"age": 1})", errc::missing_field, "1:10 /name: missing field"},
        {R"({"name": "a", "manager": {}})", errc::missing_field, "1:27 /manager/name: missing field"},
        {R"({"name": "a", "age": 1.5})", errc::type_mismatch, "1:22 /age: expected an integer, found 1.5"},
        {R"({"name": "a", "age": 1e10})", errc::out_of_range, "1:22 /age: the number 1e10 is out of the field's range"},
        {R"({"name": "a", "name": "b"})", errc::duplicate_key, "1:15: duplicate key \"name\""},
        {R"({"name": "a", "home": [1]})", errc::type_mismatch, "1:23 /home: expected an object, found an array"},
        {R"({"name": "a", "age": 1,})", errc::syntax, "1:24: invalid character '}' where a key was expected"},
        {R"({"name": "a"} x)", errc::syntax, "1:15: invalid character 'x' after the value"},
        {R"([])", errc::type_mismatch, "1:1: expected an object, found an array"},
    };
    for (auto& c : cases) {
        auto r = json::parse<person>(text(c.text));
        ASSERT_FALSE(r) << c.text;
        EXPECT_EQ(r.error().code(), c.code) << c.text;
        EXPECT_EQ(r.error().message(), sgcl::string(c.message)) << c.text;
    }
    auto seq = json::parse<sgcl::vector<sgcl::map<string, int8_t>>>(text(R"([{"a": 1}, {"b": 2, "c": 300}])"));
    ASSERT_FALSE(seq);
    EXPECT_EQ(seq.error().message(), sgcl::string("1:26 /1/c: the number 300 is out of the field's range"));
    auto key = json::parse<sgcl::map<int, int>>(text(R"({"1": 1, "x": 2})"));
    ASSERT_FALSE(key);
    EXPECT_EQ(key.error().code(), errc::type_mismatch);
    EXPECT_EQ(key.error().offset(), 9u);
    auto code_key = json::parse<sgcl::sorted_map<code, int>>(text(R"({"1-2": 1, "12": 2})"));
    ASSERT_FALSE(code_key);
    EXPECT_EQ(code_key.error().code(), errc::type_mismatch);
    using two = sgcl::array<int, 2>;
    auto fixed = json::parse<two>(text("[1, 2, 3]"));
    ASSERT_FALSE(fixed);
    EXPECT_EQ(fixed.error().message(), sgcl::string("1:1: expected an array of 2 elements"));
    using both = std::pair<int, int>;
    EXPECT_EQ(error_of(json::parse<two>(text("[1]"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(json::parse<both>(text("[1, \"a\"]"))).message(), sgcl::string("1:5 /1: expected an integer, found a string"));
    EXPECT_EQ(error_of(json::parse<color>(text("\"red\""))).code(), errc::type_mismatch);   // no names without a field
    EXPECT_EQ(error_of(json::parse<code>(text("\"12\""))).message(), sgcl::string("1:1: \"12\" is not a valid value of the field"));
    EXPECT_EQ(error_of(json::parse<point>(text("[1]"))).code(), errc::type_mismatch);
    // the same errors through a tree: the path, no place in a text
    auto tree = json::parse(text(R"({"name": "a", "manager": {"name": "b", "age": "x"}})")).value();
    auto viatree = tree.as<person>();
    ASSERT_FALSE(viatree);
    EXPECT_EQ(viatree.error().code(), errc::type_mismatch);
    EXPECT_EQ(viatree.error().path(), sgcl::string("/manager/age"));
    // unknown fields: skipped, or refused
    EXPECT_TRUE(json::parse<person>(text(R"({"name": "a", "extra": {"deep": [1, {"x": null}]}})")));
    json::options strict;
    strict.reject_unknown_fields = true;
    auto unknown = json::parse<person>(text(R"({"name": "a", "extra": 1})"), strict);
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code(), errc::unknown_field);
    EXPECT_EQ(unknown.error().offset(), 14u);
    EXPECT_EQ(error_of(tree.as<person>(strict)).code(), errc::type_mismatch);
    // a key twice inside a value skipped: refused as parse refuses it
    EXPECT_EQ(error_of(json::parse<person>(text(R"({"name": "a", "extra": {"k": 1, "k": 2}})"))).code(), errc::duplicate_key);
}

// Variants by their tag, wherever it is; errors of the tag
TEST(JsonTyped_Tests, Variants) {
    struct drawing {
        sgcl::vector<sgcl::variant<circle, square>> shapes;
        void describe(field_list& f) {
            f.add("shapes", shapes).tagged("kind", {"circle", "square"});
        }
    };
    auto d = json::parse<drawing>(text(R"({"shapes": [{"kind": "circle", "r": 1}, {"side": 2, "kind": "square"}]})"));
    ASSERT_TRUE(d) << d.error().message();
    EXPECT_EQ(std::get<0>(std::variant<circle, square>(circle{})).r, 0);
    EXPECT_EQ(d->shapes.size(), 2u);
    EXPECT_EQ(d->shapes[0].index(), 0u);
    EXPECT_EQ(sgcl::get<circle>(d->shapes[0]).r, 1.0);
    EXPECT_EQ(sgcl::get<square>(d->shapes[1]).side, 2.0);
    EXPECT_EQ(value_of(json::stringify(*d)).as_string_view(), R"({"shapes":[{"kind":"circle","r":1},{"kind":"square","side":2}]})");
    EXPECT_EQ(error_of(json::parse<drawing>(text(R"({"shapes": [{"r": 1}]})"))).message(), sgcl::string("1:20 /shapes/0/kind: missing field"));
    EXPECT_EQ(error_of(json::parse<drawing>(text(R"({"shapes": [{"kind": "hexagon"}]})"))).message(), sgcl::string("1:22 /shapes/0/kind: \"hexagon\" is none of the alternatives"));
    EXPECT_EQ(error_of(json::parse<drawing>(text(R"({"shapes": [{"kind": "circle", "r": "x"}]})"))).path(), sgcl::string("/shapes/0/r"));
    auto tree = json::parse(text(R"({"shapes": [{"side": 5, "kind": "square"}]})")).value();
    EXPECT_EQ(sgcl::get<square>(value_of(tree.as<drawing>()).shapes[0]).side, 5.0);
    // a variant with no tag given to its field cannot be written or read
    struct untagged {
        sgcl::variant<circle, square> s;
        void describe(field_list& f) {
            f.add("s", s);
        }
    };
    EXPECT_EQ(error_of(json::stringify(untagged{})).code(), errc::unsupported_value);
    EXPECT_EQ(error_of(json::parse<untagged>(text(R"({"s": {}})"))).code(), errc::unsupported_value);
}

TEST(JsonTyped_Tests, OmitEmptyAndAsString) {
    EXPECT_EQ(value_of(json::stringify(empties{})).as_string_view(), "{}");
    empties full;
    full.i = 1;
    full.b = true;
    full.d = 0.5;
    full.s = "s";
    full.v = {1};
    full.o = 0;
    full.p = sgcl::make_tracked<address>();
    full.m = {{"k", 0}};
    full.rec.city = "c";
    EXPECT_EQ(value_of(json::stringify(full)).as_string_view(), R"({"i":1,"b":true,"d":0.5,"s":"s","v":[1],"o":0,"p":{"city":"","street":""},"m":{"k":0},"rec":{"city":"c","street":""}})");
    quoted q{-12, 2.5, true, 7};
    auto t = json::stringify(q);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->as_string_view(), R"({"n":"-12","d":"2.5","b":"true","o":"7"})");
    auto back = json::parse<quoted>(*t).value();
    EXPECT_EQ(back.n, -12);
    EXPECT_EQ(back.d, 2.5);
    EXPECT_TRUE(back.b);
    EXPECT_EQ(back.o, uint16_t(7));
    EXPECT_EQ(error_of(json::parse<quoted>(text(R"({"n": 12})"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(json::parse<quoted>(text(R"({"n": "12x"})"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(json::parse<quoted>(text(R"({"o": "70000"})"))).code(), errc::out_of_range);
    EXPECT_EQ(error_of(json::parse<quoted>(text(R"({"b": "yes"})"))).code(), errc::type_mismatch);
}

// An enumeration is empty by its underlying value (omit_empty's page), an
// == of the program's own never called: one that disagreed left the wrong
// values out, one that threw ended the program (is_empty is noexcept for an
// enumeration; DESIGN 1650)
TEST(JsonTyped_Tests, OmitEmptyOfAnEnumerationNeverCallsItsOwnEquality) {
    EXPECT_EQ(value_of(json::stringify(own_equalities{contrary::some, refusing::none})).as_string_view(), R"({"c":1})");
    EXPECT_EQ(value_of(json::stringify(own_equalities{})).as_string_view(), "{}");
    EXPECT_EQ(value_of(json::stringify(own_equalities{contrary::some, refusing::some})).as_string_view(), R"({"c":1,"r":-1})");
}

// Numbers into typed fields: exactly or not at all, each type rounded once
TEST(JsonTyped_Tests, Numbers) {
    // an integer field takes a number whose value is an integer: 1.0 and
    // 1e2 are 1 and 100 (Go's v2 refuses both: a difference by name)
    EXPECT_EQ(json::parse<int>(text("1.0")), 1);
    EXPECT_EQ(json::parse<int>(text("1e2")), 100);
    EXPECT_EQ(json::parse<int>(text("-0")), 0);
    EXPECT_EQ(error_of(json::parse<int>(text("1.5"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(json::parse<uint8_t>(text("256"))).code(), errc::out_of_range);
    EXPECT_EQ(error_of(json::parse<uint8_t>(text("-1"))).code(), errc::out_of_range);
    EXPECT_EQ(json::parse<int8_t>(text("-128")), int8_t(-128));
    EXPECT_EQ(error_of(json::parse<int64_t>(text("9223372036854775808"))).code(), errc::out_of_range);
    EXPECT_EQ(json::parse<uint64_t>(text("18446744073709551615")), UINT64_MAX);
    EXPECT_EQ(error_of(json::parse<uint64_t>(text("1e30"))).code(), errc::out_of_range);
    // a float is rounded from the decimal, never from a double: this
    // literal is a hair over the halfway point between 1 and the next
    // float; a double rounds it onto the halfway point, and the float from
    // that double is 1 (the tie to even) where the right one is the next
    auto f = json::parse<float>(text("1.00000005960464477539062501"));
    ASSERT_TRUE(f);
    EXPECT_EQ(*f, 1.00000012f);
    EXPECT_EQ(float(1.00000005960464477539062501), 1.0f);   // the double's way: rounded twice, wrong
    EXPECT_EQ(error_of(json::parse<float>(text("3.4028236e38"))).code(), errc::out_of_range);
    EXPECT_EQ(error_of(json::parse<double>(text("1e400"))).code(), errc::out_of_range);
    EXPECT_EQ(json::parse<double>(text("1e-400")), 0.0);
    // written: a float's own digits, NaN refused with its path
    struct floats {
        float f = 0.1f;
        double d = 0;
        void describe(field_list& fl) {
            fl.add("f", f);
            fl.add("d", d);
        }
    };
    EXPECT_EQ(value_of(json::stringify(floats{})).as_string_view(), R"({"f":0.1,"d":0})");
    auto nan = json::stringify(floats{0.1f, std::nan("")});
    ASSERT_FALSE(nan);
    EXPECT_EQ(nan.error().code(), errc::unsupported_value);
    EXPECT_EQ(nan.error().path(), sgcl::string("/d"));
    EXPECT_EQ(error_of(json::stringify(sgcl::vector<double>{1, INFINITY})).path(), sgcl::string("/1"));
    // null into a field that is not optional: its default (Go's v2)
    auto p = json::parse<person>(text(R"({"name": "n", "age": null, "home": null})")).value();
    EXPECT_EQ(p.age, 0);
    EXPECT_FALSE(p.home);
    auto e = json::parse<everything>(text(R"({"v": null, "m": null, "home": null, "c": null})")).value();
    EXPECT_TRUE(e.v.empty());
    EXPECT_EQ(e.c, color::red);
}

// An enum's name that is not there, a value past the names
TEST(JsonTyped_Tests, Enums) {
    struct paint {
        color c = color::red;
        void describe(field_list& f) {
            f.add("c", c).names({"red", "green", "blue"});
        }
    };
    EXPECT_EQ(value_of(json::parse<paint>(text(R"({"c": "green"})"))).c, color::green);
    EXPECT_EQ(error_of(json::parse<paint>(text(R"({"c": "pink"})"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(json::parse<paint>(text(R"({"c": 1})"))).code(), errc::type_mismatch);
    EXPECT_EQ(error_of(json::stringify(paint{color(7)})).code(), errc::unsupported_value);
    EXPECT_EQ(value_of(json::stringify(level::high)).as_string_view(), "2");
    EXPECT_EQ(error_of(json::parse<level>(text("256"))).code(), errc::out_of_range);
}

// A cycle when writing is found by the depth, with its path; a list 511
// long is read on a thread of small_stack::on_stack's 512 KB (SanitizerFactor
// times that under a sanitizer, tests/common/small_stack.h). The typed
// reader goes by calls for its first 32 levels and by frames below them
// (DESIGN 1480): the walks at their limit on 128 KB are
// EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack
TEST(JsonTyped_Tests, CyclesAndDepth) {
    sgcl::tracked_ptr<node> a = sgcl::make_tracked<node>();
    a->next = a;
    auto cycle = json::stringify(*a);
    ASSERT_FALSE(cycle);
    EXPECT_EQ(cycle.error().code(), errc::unsupported_value);
    EXPECT_TRUE(cycle.error().path().as_string_view().starts_with("/next/next/next"));
    std::string deep;
    for (int i = 0; i < 511; ++i) {
        deep += "{\"value\": " + std::to_string(i) + ", \"next\": ";
    }
    deep += "null" + std::string(511, '}');
    bool ok = false;
    size_t length = 0;
    small_stack::on_stack([&] {
        auto r = json::parse<node>(text(deep));
        ok = r.has_value();
        for (auto p = r ? r->next : nullptr; p; p = p->next) {
            ++length;
        }
    });
    EXPECT_TRUE(ok);
    EXPECT_EQ(length, 510u);
    std::string too_deep;
    for (int i = 0; i < 513; ++i) {
        too_deep += "{\"next\": ";
    }
    too_deep += "null" + std::string(513, '}');
    EXPECT_EQ(error_of(json::parse<node>(text(too_deep))).code(), errc::depth_limit);
}

// Records one at a time from a stream, and written into one
TEST(JsonTyped_Tests, ReaderAndWriter) {
    std::string lines;
    for (int i = 0; i < 200; ++i) {
        lines += "{\"name\": \"p" + std::to_string(i) + "\", \"age\": " + std::to_string(i) + ", \"home\": {\"city\": \"c\"}}\n";
    }
    lines += "{\"age\": 5}\n";
    for (size_t n : {0, 1, 7, 100}) {
        sgcl::tracked_ptr<json::reader> r = n ? sgcl::make_tracked<json::reader>(sgcl::make_tracked<dribble>(lines, n)) : sgcl::make_tracked<json::reader>(text(lines));
        int i = 0;
        while (r->more()) {
            auto p = r->read<person>();
            if (!p) {
                break;
            }
            EXPECT_EQ(p->age, i);
            EXPECT_EQ(p->home->city, sgcl::string("c"));
            ++i;
        }
        EXPECT_EQ(i, 200);
        ASSERT_TRUE(r->last_error());
        EXPECT_EQ(r->last_error()->code(), errc::missing_field);
        EXPECT_EQ(r->last_error()->path(), sgcl::string("/name"));
        EXPECT_EQ(r->last_error()->line(), 201u);
    }
    // a stream parsed whole as a T
    auto whole = json::parse<sgcl::vector<int>>(sgcl::make_tracked<dribble>(std::string("[1, 2, 3]"), 2));
    ASSERT_TRUE(whole);
    EXPECT_EQ(whole->size(), 3u);
    // the writer: typed values and the rest mixed
    sgcl::tracked_ptr out = sgcl::make_tracked<sink>();
    json::writer w(out);
    w.value(address{"a", "b"}).begin_array().value(person{"x", 1, {}, {}}).value(sgcl::vector<int>{1}).end_array();
    EXPECT_TRUE(w.flush());
    EXPECT_EQ(out->text, "{\"city\":\"a\",\"street\":\"b\"}\n[{\"name\":\"x\",\"age\":1,\"home\":null,\"manager\":null},[1]]\n");
    sgcl::tracked_ptr bad = sgcl::make_tracked<sink>();
    json::writer wb(bad);
    wb.value(sgcl::vector<double>{1, NAN});
    auto f = wb.flush();
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().message(), sgcl::string("json: /1: NaN is not a JSON number: unsupported value"));
    // in a task
    auto t = sgcl::async::spawn([](std::string lines) -> sgcl::async::task<int> {
        json::reader r(sgcl::make_tracked<dribble>(lines, 5));
        int i = 0;
        while (co_await r.async_more()) {
            auto p = co_await r.async_read<person>();
            if (!p) {
                break;
            }
            ++i;
        }
        auto whole = co_await json::async_parse<sgcl::vector<int>>(sgcl::make_tracked<dribble>(std::string("[4, 5]"), 1));
        co_return i == 200 && whole && whole->size() == 2 ? 1 : 0;
    }(lines));
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

// json::from<T>: the value of a T, as xml::from makes an element of one
TEST(JsonTyped_Tests, AValueFromAT) {
    address a{string("Kraków"), "Floriańska"};
    auto j = json::from(a);
    ASSERT_TRUE(j);
    EXPECT_EQ(exact_string((*j)["city"]), string("Kraków"));
    EXPECT_EQ(value_of(j->as<address>()), a);                  // and back
    auto n = json::from(42);
    ASSERT_TRUE(n);
    EXPECT_EQ(exact_int(*n), 42);
    auto nan = json::from(std::numeric_limits<double>::quiet_NaN());
    EXPECT_FALSE(nan);                                        // what stringify refuses, from refuses
}

namespace typed {
    // A struct without initializers behind a pointer field: what the input
    // does not name is value-initialized (zero), as a member of the outer
    // object would be
    struct bare {
        int64_t a;
        int64_t b;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct holds_bare {
        sgcl::tracked_ptr<bare> p;
        void describe(field_list& f) {
            f.add("p", p);
        }
    };
}

// A pointer field read from the input makes its object value-initialized:
// a field the input leaves out is zero, also where the object's slot held
// another object's bytes before
TEST(JsonTyped_Tests, APointerFieldsMissingMembersAreZero) {
    sgcl::vector<sgcl::tracked_ptr<typed::bare>> kept;
    {
        sgcl::vector<sgcl::tracked_ptr<typed::bare>> all;
        for (int i = 0; i < 20000; ++i) {
            all.push_back(sgcl::make_tracked<typed::bare>(typed::bare{0x5A5A5A5A, 0x5A5A5A5A}));
        }
        for (size_t i = 0; i < all.size(); i += 8) {
            kept.push_back(all[i]);   // the pages stay the type's: their free slots keep the bytes
        }
    }
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);
    for (int i = 0; i < 2000; ++i) {
        auto h = json::parse<typed::holds_bare>(text(R"({"p": {"a": 1}})"));
        ASSERT_TRUE(h) << h.error().message();
        ASSERT_TRUE(h->p);
        EXPECT_EQ(h->p->a, 1);
        ASSERT_EQ(h->p->b, 0) << i;
    }
    EXPECT_FALSE(kept.empty());
}

namespace typed {
    // options set through a field kept past the next add
    struct kept_options {
        int a = 0;
        int b = 0;
        void describe(field_list& f) {
            auto first = f.add("a", a);
            f.add("b", b);
            first.omit_empty();
        }
    };

    // alternatives with no operator==: a variant of them has none either
    struct plain_circle {
        double r = 0;
        void describe(field_list& f) {
            f.add("r", r);
        }
    };

    struct plain_square {
        double side = 0;
        void describe(field_list& f) {
            f.add("side", side);
        }
    };

    struct plain_shapes {
        std::variant<plain_circle, plain_square> one;
        std::variant<plain_circle, plain_square> other;
        void describe(field_list& f) {
            f.add("one", one).tagged("kind", {"circle", "square"});
            f.add("other", other).tagged("kind", {"circle", "square"}).omit_empty();
        }
    };

    struct nested_unknown {
        int a = 0;
        address home;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("home", home);
        }
    };

    struct not_a_number {
        double x = 0;
        void describe(field_list& f) {
            f.add("x", x);
        }
    };
}

// A field is made by add alone: no default one, no copy of one
TEST(JsonTyped_Tests, AFieldIsMadeByAddAlone) {
    EXPECT_FALSE(std::is_default_constructible_v<sgcl::field_list::field>);
    EXPECT_FALSE(std::is_copy_constructible_v<sgcl::field_list::field>);
    EXPECT_FALSE(std::is_copy_assignable_v<sgcl::field_list::field>);
}

// The options of a field go to the field add made it for, also when
// another field was added since
TEST(JsonTyped_Tests, OptionsGoToTheirField) {
    EXPECT_EQ(value_of(json::stringify(typed::kept_options{})).as_string_view(), R"({"b":0})");
    EXPECT_EQ(value_of(json::stringify(typed::kept_options{1, 2})).as_string_view(), R"({"a":1,"b":2})");
}

// A variant of types without == is written and read; omit_empty never
// finds it empty, as there is nothing to compare it with
TEST(JsonTyped_Tests, VariantsOfTypesWithoutEquality) {
    typed::plain_shapes s;
    s.one = typed::plain_square{2};
    auto t = value_of(json::stringify(s));
    EXPECT_EQ(t.as_string_view(), R"({"one":{"kind":"square","side":2},"other":{"kind":"circle","r":0}})");
    auto back = value_of(json::parse<typed::plain_shapes>(t));
    EXPECT_EQ(std::get<1>(back.one).side, 2.0);
    EXPECT_EQ(back.other.index(), 0u);
}

// The errors of a value with no input text (stringify, from, as) have no
// place, only the path; an unknown field's path is the field's
TEST(JsonTyped_Tests, ErrorsWithoutAText) {
    typed::not_a_number nan{std::nan("")};
    EXPECT_EQ(error_of(json::stringify(nan)).message(), sgcl::string("/x: NaN is not a JSON number"));
    EXPECT_EQ(error_of(json::from(nan)).message(), sgcl::string("/x: NaN is not a JSON number"));
    EXPECT_EQ(error_of(json::stringify(std::nan(""))).message(), sgcl::string("NaN is not a JSON number"));
    EXPECT_EQ(error_of(json::parse(text(R"({"a": "x"})")).value().as<typed::nested_unknown>()).message(),
              sgcl::string("/a: expected an integer, found a string"));
    json::options strict;
    strict.reject_unknown_fields = true;
    auto tree = json::parse(text(R"({"a": 1, "home": {"city": "x", "zip": 1}})")).value();
    EXPECT_EQ(error_of(tree.as<typed::nested_unknown>(strict)).message(), sgcl::string("/home/zip: unknown field \"zip\""));
    EXPECT_EQ(error_of(tree.as<typed::nested_unknown>(strict)).path(), sgcl::string("/home/zip"));
    auto top = json::parse(text(R"({"a": 1, "b": 2})")).value();
    EXPECT_EQ(error_of(top.as<typed::nested_unknown>(strict)).message(), sgcl::string("/b: unknown field \"b\""));
    // the same read from the text: the place and the same path
    EXPECT_EQ(error_of(json::parse<typed::nested_unknown>(text(R"({"a": 1, "home": {"city": "x", "zip": 1}})"), strict)).message(),
              sgcl::string("1:32 /home/zip: unknown field \"zip\""));
    EXPECT_EQ(error_of(json::parse<typed::nested_unknown>(text(R"({"a": 1, "b": 2})"), strict)).message(),
              sgcl::string("1:10 /b: unknown field \"b\""));
}

// ---------------------------------------------------------------- the walks by frames (DESIGN 1480)

namespace frames_typed {
    using namespace sgcl;
    using namespace sgcl::encoding;

    // SGCL_TYPED_WALKS_BY_FRAMES=1 in the environment runs every typed walk
    // of the program by frames from its first level (the hook of
    // encoding/detail/typed_walks.h): the typed tests of json run so
    // against the frames, by filter, as against the calls without it. Read
    // before main; an unset or empty variable leaves the hook as it is
    const bool by_frames_from_env = [] {
        const char* e = std::getenv("SGCL_TYPED_WALKS_BY_FRAMES");
        if (e && e[0] == '1') {
            encoding::detail::typed_walks_by_frames = true;
        }
        return true;
    }();

    // The hook set for a scope: the walks begun in it by frames (true) or
    // by calls for their first levels (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    // n records, one inside the other: the deepest at depth n - 1
    std::string chain_text(size_t n) {
        std::string t;
        for (size_t i = 1; i < n; ++i) {
            t += "{\"value\": 1, \"next\": ";
        }
        return t + "{\"value\": 1}" + std::string(n - 1, '}');
    }

    tracked_ptr<typed::node> chain_of(size_t n) {
        tracked_ptr<typed::node> head;
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<typed::node> c = make_tracked<typed::node>();
            c->value = int(i);
            c->next = head;
            head = c;
        }
        return head;
    }

    size_t chain_length(const typed::node& c) {
        size_t n = 1;
        for (const typed::node* p = c.next.get(); p; p = p->next.get()) {
            ++n;
        }
        return n;
    }

    template<class G, class F>
    void linear_in(const char* what, G gen, F call, const memory_linearity::Options& o) {
        const memory_linearity::Result r = memory_linearity::measure(gen, call, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        ::testing::Test::RecordProperty(what, r.describe());
        EXPECT_TRUE(r.ok) << what << ": " << r.describe();
    }

    // The memory a level of a chain by frames, measured in Debug (the
    // figures in the test's record, printed by the final code), each bound
    // the level's composition below with about a tenth of slack. A frame
    // past the inline eight lies in a block of FrameStack's, the blocks
    // doubling: between n and 4n levels 1.024 frames a level are allocated
    // at 2000 and 8000, 1.067 at 120 and 480. A level of a reader's or a
    // writer's way is one link of KeptWay, 48 B (the anchor of the object
    // the record's pointer leads to), in a vector doubling with a copy:
    // 1.024 links a level at 2000 and 8000 (49 B) where the run's peak
    // falls after a growth, up to 1.536 (74 B) where it falls inside one,
    // the old block and the new alive, and 2.048 allocated (98 B); at 120
    // and 480, 51 B, up to 77 B, and 102 B allocated (DESIGN 1528).
    // Read from the document (json::as): the level of package 1507, its
    // record, the frame and the object held while its fields are read,
    // 175 B peak and 176 B allocated, and the way: the frame's place and
    // count of the program's runs (24 B more of a frame of 160 B, 24.6 B a
    // level) and the link, at most 273 B peak and 299 B allocated; the
    // final code prints 272 B and 299 B. From the text (json::parse<T>):
    // its record, the walk's frame, the object held, the reader's frame of
    // the record's depth (a RecordFrame by unique_ptr and its seen bits,
    // kept for the depth as the calls keep it) and the count of its object,
    // 343 B peak and 448 B allocated before the way, and the way: 32 B more
    // of a frame of 152 B (32.8 B a level) and the link, at most 450 B peak
    // and 580 B allocated; the final code prints 425 B and 579 B
    constexpr memory_linearity::Options FramesMemory{.n = 2000, .peak_per_unit = 300, .allocated_per_unit = 330};
    constexpr memory_linearity::Options FramesMemoryFromText{.n = 2000, .peak_per_unit = 495, .allocated_per_unit = 640};
    // Written by frames: the walk's frame of a record, the object its
    // pointer leads to held while it is written, and the text, 130 B peak
    // and 130 B allocated a level before package 1507's way; the way since:
    // the frame's place (16 B more of a frame of 88 B, 17.1 B a level at
    // 120 and 480 levels) and the link, at most 224 B peak and 250 B
    // allocated; the final code prints 224 B and 249 B (stringify's limit
    // is 512)
    constexpr memory_linearity::Options FramesMemoryWritten{.n = 120, .peak_per_unit = 250, .allocated_per_unit = 275};

    struct jtree;

    struct jleaf {
        int32_t x = 0;
        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    struct jbranch {
        tracked_ptr<jtree> t;
        void describe(field_list& f);
    };

    // A record a mapper reads and writes as the jtree it points to (a value
    // form), described plainly as an object of that pointer
    struct jref {
        tracked_ptr<jtree> t;
        void describe(field_list& f);
    };

    // A level of every kind the frames have: a record, a sequence kept in
    // place, a map of text keys, a map of number keys (a key its type
    // refuses), a sequence made apart (dynamic_array) and a set, a fixed
    // array, a pair, an optional, a pointer, a tagged variant; a record a
    // mapper's value form reads, a number its representations read, and a
    // concurrent set (one that cannot be moved: by a pointer)
    struct jtree {
        int32_t v = 0;
        vector<tracked_ptr<jtree>> kids;
        map<string, tracked_ptr<jtree>> named;
        map<int32_t, tracked_ptr<jtree>> numbered;
        dynamic_array<tracked_ptr<jtree>> made;
        set<string> tags;
        std::array<int32_t, 2> two{};
        std::pair<int32_t, tracked_ptr<jtree>> pair;
        optional<int32_t> maybe;
        tracked_ptr<jtree> next;
        variant<jleaf, jbranch> alt;
        jref ref;
        double len = 0;
        tracked_ptr<concurrent::sorted_set<int32_t>> cset;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("kids", kids).omit_empty();
            f.add("named", named).omit_empty();
            f.add("numbered", numbered).omit_empty();
            f.add("made", made).omit_empty();
            f.add("tags", tags).omit_empty();
            f.add("two", two);
            f.add("pair", pair);
            f.add("maybe", maybe);
            f.add("next", next);
            f.add("alt", alt).tagged("kind", {"leaf", "branch"});
            f.add("ref", ref);
            f.add("len", len);
            f.add("cset", cset);
        }
    };

    void jbranch::describe(field_list& f) {
        f.add("t", t);
    }

    void jref::describe(field_list& f) {
        f.add("t", t);
    }

    // jtree through a mapper, every entry read and written: a constraint
    // on v, next through a setter (which refuses a record of v 996) and a
    // getter giving its value, ref through its value form (the jtree it
    // points to), len through a representation ({"pt": x} written, {"pt":
    // x} or {"in": x} read)
    mapper<jtree> jtree_mapper() {
        auto as_ref = mapper<jref>([](jref& r, const tracked_ptr<jtree>& t) { r.t = t; }, [](const jref& r) { return r.t; });
        auto length = mapper<double>({{"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }}, {"in", [](double& v, double x) { v = x * 72; }}});
        return mapper<jtree>({
            {"v", &jtree::v, &jtree::v, {.max = 997}},
            {"kids", &jtree::kids, &jtree::kids, {.omit_empty = true}},
            {"named", &jtree::named, &jtree::named, {.omit_empty = true}},
            {"numbered", &jtree::numbered, &jtree::numbered, {.omit_empty = true}},
            {"made", &jtree::made, &jtree::made, {.omit_empty = true}},
            {"tags", &jtree::tags, &jtree::tags, {.omit_empty = true}},
            {"two", &jtree::two, &jtree::two},
            {"pair", &jtree::pair, &jtree::pair},
            {"maybe", &jtree::maybe, &jtree::maybe},
            {"next",
             [](jtree& t, const tracked_ptr<jtree>& v) -> expected<void, string> {
                 if (v && v->v == 996) {
                     return unexpected(string("a next of 996"));
                 }
                 t.next = v;
                 return {};
             },
             [](const jtree& t) { return t.next; }},
            {"alt", &jtree::alt, &jtree::alt, {.names = {"leaf", "branch"}, .tag = "kind"}},
            {"ref", &jtree::ref, &jtree::ref, as_ref},
            {"len", &jtree::len, &jtree::len, length},
            {"cset", &jtree::cset, &jtree::cset},
        });
    }

    struct jrandom {
        uint64_t s;
        uint32_t next() {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            return uint32_t(s >> 11);
        }
        uint32_t below(uint32_t n) {
            return next() % n;
        }
    };

    // A tree of at most `budget` nodes going `depth` levels down along one
    // of its slots, the others filled at random as it goes
    tracked_ptr<jtree> jtree_of(jrandom& r, uint32_t depth, size_t& budget) {
        tracked_ptr<jtree> t = make_tracked<jtree>();
        --budget;
        t->v = int32_t(r.below(1000));
        t->two = {int32_t(r.below(9)), int32_t(r.below(9))};
        if (r.below(2)) {
            t->maybe = int32_t(r.below(50));
        }
        if (r.below(3) == 0) {
            t->tags.insert(string("t" + std::to_string(r.below(5))));
            t->tags.insert(string("u"));
        }
        if (r.below(4) == 0) {
            t->len = double(r.below(8)) / 2;
        }
        if (r.below(5) == 0) {
            t->cset = make_tracked<concurrent::sorted_set<int32_t>>();
            t->cset->insert(int32_t(r.below(9)));
            t->cset->insert(int32_t(r.below(9)));
        }
        if (depth == 0 || budget == 0) {
            return t;
        }
        auto child = [&](uint32_t d) { return budget ? jtree_of(r, d, budget) : make_tracked<jtree>(); };
        // the slot the depth goes on, and a shallow sibling now and then
        switch (r.below(9)) {
            case 0:
                t->kids.push_back(child(depth - 1));
                break;
            case 1:
                t->named.insert_or_assign(string("k" + std::to_string(r.below(4))), child(depth - 1));
                break;
            case 2:
                t->numbered.insert_or_assign(int32_t(r.below(100)), child(depth - 1));
                break;
            case 3:
                t->made = dynamic_array<tracked_ptr<jtree>>(1);
                t->made[0] = child(depth - 1);
                break;
            case 4:
                t->pair = {int32_t(r.below(7)), child(depth - 1)};
                break;
            case 5:
                t->alt = jbranch{child(depth - 1)};
                break;
            case 6:
                t->ref.t = child(depth - 1);
                break;
            default:
                t->next = child(depth - 1);
                break;
        }
        if (r.below(4) == 0) {
            t->kids.push_back(child(r.below(3)));
        }
        return t;
    }

    // What a read gives: its value written again, or its failure whole
    std::string jread_outcome(const expected<jtree, json::error>& r) {
        if (!r) {
            return "error " + std::to_string(int(r.error().code())) + " at " + std::to_string(r.error().offset()) + " " + std::string(r.error().path().as_string_view()) + ": " + std::string(r.error().message().as_string_view());
        }
        auto w = json::stringify(*r);
        return w ? std::string(w->as_string_view()) : "unwritable";
    }

    std::string jwrite_outcome(const expected<string, json::error>& w) {
        if (!w) {
            return "error " + std::to_string(int(w.error().code())) + " " + std::string(w.error().path().as_string_view()) + ": " + std::string(w.error().message().as_string_view());
        }
        return std::string(w->as_string_view());
    }
}

// The three walks by frames from their first level (the hook) at json's
// limit, 512 levels, and one past it, on a thread of 128 KB; the same by
// calls for 32 levels, with the stack each takes, is
// EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack
TEST(JsonTyped_Tests, FramesAtTheLimitOnASmallStack) {
    using namespace frames_typed;
    walks_by_frames hook(true);
    const std::string at = chain_text(512);
    const std::string past = chain_text(513);
    json::options deeper;
    deeper.max_depth = 1024;
    const json dom_at = value_of(json::parse(sgcl::string_view(at)));
    const json dom_past = value_of(json::parse(sgcl::string_view(past), deeper));
    tracked_ptr<typed::node> c_at = chain_of(512);
    tracked_ptr<typed::node> c_past = chain_of(513);
    size_t parsed = 0, read = 0, written = 0;
    errc parse_past{}, as_past{}, write_past{};
    small_stack::on_stack([&] {
        if (auto r = json::parse<typed::node>(sgcl::string_view(at))) {
            parsed = chain_length(*r);
        }
        if (auto r = dom_at.as<typed::node>()) {
            read = chain_length(*r);
        }
        if (auto w = json::stringify(*c_at)) {
            written = w->size();
        }
        auto p = json::parse<typed::node>(sgcl::string_view(past));
        parse_past = p ? errc{} : p.error().code();
        auto a = dom_past.as<typed::node>();
        as_past = a ? errc{} : a.error().code();
        auto w = json::stringify(*c_past);
        write_past = w ? errc{} : w.error().code();
    }, 128 * 1024);
    EXPECT_EQ(parsed, 512u);
    EXPECT_EQ(read, 512u);
    EXPECT_GT(written, 0u);
    EXPECT_EQ(parse_past, errc::depth_limit);
    EXPECT_EQ(as_past, errc::depth_limit);
    EXPECT_EQ(write_past, errc::unsupported_value);
}

// The frames read and write what the calls read and write, and fail where
// and as the calls fail (the code, the place, the path, the words): trees
// of every kind of level, 1 to 70 levels deep (across the 32 the calls
// serve), whole, cut short and with a byte changed; by their description
// and through a mapper of setters, a getter, a constraint, a value form
// and representations. The calls are the oracle here; the json typed
// tests run against the frames by the environment's hook
// (SGCL_TYPED_WALKS_BY_FRAMES=1) hold both to the expected values of
// their own
TEST(JsonTyped_Tests, FramesReadAsTheCalls) {
    using namespace frames_typed;
    jrandom r{0x9E3779B97F4A7C15ull};
    const mapper<jtree> m = jtree_mapper();
    size_t texts = 0;
    size_t failures[2] = {0, 0};
    size_t deep = 0;
    const char changes[] = "]}{[,:1x\" ";
    for (uint32_t round = 0; round < 300; ++round) {
        size_t budget = 200;
        const uint32_t depth = 1 + r.below(70);
        tracked_ptr<jtree> t = jtree_of(r, depth, budget);
        deep += depth > 32;
        // by the description (way 0) and through the mapper (way 1)
        for (int way = 0; way < 2; ++way) {
            std::string by_calls_w, by_frames_w;
            {
                walks_by_frames hook(false);
                by_calls_w = jwrite_outcome(way ? json::stringify(*t, m) : json::stringify(*t));
            }
            {
                walks_by_frames hook(true);
                by_frames_w = jwrite_outcome(way ? json::stringify(*t, m) : json::stringify(*t));
            }
            ASSERT_EQ(by_frames_w, by_calls_w) << "round " << round << " way " << way;
            const std::string whole = by_calls_w;
            std::vector<std::string> inputs{whole};
            for (int k = 0; k < 12; ++k) {
                const size_t at = r.below(uint32_t(whole.size()));
                inputs.push_back(whole.substr(0, at));
                std::string changed = whole;
                changed[at] = changes[r.below(sizeof changes - 1)];
                inputs.push_back(changed);
            }
            for (const std::string& in : inputs) {
                ++texts;
                std::string calls, frames, as_calls, as_frames;
                const auto dom = json::parse(sgcl::string_view(in));
                {
                    walks_by_frames hook(false);
                    auto x = way ? json::parse(sgcl::string_view(in), m) : json::parse<jtree>(sgcl::string_view(in));
                    failures[way] += !x;
                    calls = jread_outcome(x);
                    if (dom) {
                        as_calls = jread_outcome(way ? dom->as(m) : dom->as<jtree>());
                    }
                }
                {
                    walks_by_frames hook(true);
                    frames = jread_outcome(way ? json::parse(sgcl::string_view(in), m) : json::parse<jtree>(sgcl::string_view(in)));
                    if (dom) {
                        as_frames = jread_outcome(way ? dom->as(m) : dom->as<jtree>());
                    }
                }
                ASSERT_EQ(frames, calls) << "round " << round << " way " << way << ": " << in;
                ASSERT_EQ(as_frames, as_calls) << "round " << round << " way " << way << ": " << in;
            }
        }
    }
    // the deep paths reached, and the failures as well as the reads, both ways
    EXPECT_GT(deep, 100u);
    EXPECT_GT(failures[0], texts / 8);
    EXPECT_GT(failures[1], texts / 8);
    EXPECT_LT(failures[0] + failures[1], texts);
}

// ---- a concurrent set changed while it is written

namespace frames_typed {
    struct erasing;

    // the set an erasing value of id 1000 erases its other elements from
    // while it is written, once, with two collections after
    concurrent::sorted_set<erasing>* erase_from = nullptr;

    struct erasing {
        int64_t id = 0;
        json to_json() const;
        static optional<erasing> from_json(const json&) {
            return erasing{};
        }
        friend bool operator==(const erasing&, const erasing&) = default;
        friend bool operator<(const erasing& a, const erasing& b) {
            return a.id < b.id;
        }
    };

    json erasing::to_json() const {
        if (id == 1000 && erase_from) {
            concurrent::sorted_set<erasing>* s = erase_from;
            erase_from = nullptr;
            // what another thread may do at any moment (the set's page:
            // every member from any thread, concurrently with any other)
            for (int64_t i = 1; i < 64; ++i) {
                s->erase(erasing{1000 + i});
            }
            collector::force_collect(true);
            collector::force_collect(true);
            // the memory of the erased elements given out again
            vector<tracked_ptr<erasing>> fill;
            for (int64_t i = 0; i < 4000; ++i) {
                fill.push_back(make_tracked<erasing>(erasing{777000 + i}));
            }
        }
        return json(id);
    }

    // a chain of records, the set at its end
    struct erasing_chain {
        tracked_ptr<erasing_chain> next;
        concurrent::sorted_set<erasing> s;
        void describe(field_list& f) {
            f.add("next", next);
            f.add("s", s);
        }
    };

    // the chain of `levels` records written, the deepest's set of ids 1000
    // to 1063 changed while it is written
    std::string write_erasing(size_t levels) {
        tracked_ptr<erasing_chain> head = make_tracked<erasing_chain>();
        tracked_ptr<erasing_chain> at = head;
        for (size_t i = 1; i < levels; ++i) {
            at->next = make_tracked<erasing_chain>();
            at = at->next;
        }
        for (int64_t i = 0; i < 64; ++i) {
            at->s.insert(erasing{1000 + i});
        }
        erase_from = &at->s;
        auto w = json::stringify(*head);
        erase_from = nullptr;
        return w ? std::string(w->as_string_view()) : "error " + std::string(w.error().message().as_string_view());
    }
}

// A concurrent set's elements are written inside its own iteration, which
// alone keeps an element another thread may erase: by the calls and by the
// frames alike, at the first level and below the calls' 32. Erased while
// the set is written, after its first element and collected, its other
// elements are not written; the old frames took the elements' places
// first and wrote all 64 from memory the collector had freed
TEST(JsonTyped_Tests, FramesWriteAConcurrentSetInsideItsIteration) {
    using namespace frames_typed;
    for (size_t levels : {size_t(1), size_t(40)}) {
        std::string by_calls, by_frames;
        {
            walks_by_frames hook(false);
            by_calls = write_erasing(levels);
        }
        {
            walks_by_frames hook(true);
            by_frames = write_erasing(levels);
        }
        EXPECT_EQ(by_frames, by_calls) << levels;
        // no id of an element erased before the iteration met it
        for (const std::string& w : {by_calls, by_frames}) {
            EXPECT_NE(w.find("[1000"), std::string::npos) << w.substr(0, 200);
            for (int64_t i = 1; i < 64; ++i) {
                EXPECT_EQ(w.find(std::to_string(1000 + i)), std::string::npos) << levels << ": " << w.substr(0, 400);
            }
        }
    }
}

// The object a pointer leads the writer to, held while its fields are
// written: a getter, a value form or a to_json of a link below it lets go of
// the program's last pointer to it and collects (held_while_written.h), by
// frames from the first level (the hook) and below the calls' 32 levels,
// the victim's frame past the eight a walk keeps on its stack. Nothing of
// the victim dies while the writer owes its fields, the text is the chain's
// as it stood when the writing began, and the victim dies once the writing
// ends. On the old code the frames kept the object by its place alone, in
// memory the collector does not read, and it died under the writing
TEST(JsonTyped_Tests, FramesHoldAnObjectTheProgramLetsGoOf) {
    using namespace frames_typed;
    using namespace held_while_written;
    const mapper_view<held_link> view = link_view();
    auto write = [&](const held_link& l) -> std::string {
        auto w = json::stringify(l, view);
        return w ? std::string(w->as_string_view()) : "error " + std::string(w.error().message().as_string_view());
    };
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (trigger k : {trigger::getter, trigger::value_form, trigger::to_json}) {
            const outcome o = run(k, write);
            ASSERT_TRUE(o.fired) << from_first << " " << int(k);
            EXPECT_EQ(o.seen_dead, 0) << from_first << " " << int(k) << ": the victim died while the writer owed its fields";
            EXPECT_EQ(o.written, o.unchanged) << from_first << " " << int(k);
            EXPECT_NE(o.unchanged.find("\"tail\":1052"), std::string::npos) << o.unchanged.substr(0, 200);
            EXPECT_EQ(o.dead_after, 1) << from_first << " " << int(k);
        }
    }
}

namespace held_while_read {
    using namespace sgcl;
    using namespace sgcl::encoding;
    using held_while_written::held_link;
    using held_while_written::Links;
    using held_while_written::Trigger;
    using held_while_written::Victim;
    using held_while_written::victims_dead;

    // What the program's setters do while the chain is read: a setter of a
    // link's next drops the value it was given (the victim, read whole) and
    // collects; or a setter below the victim lets go of the pointer that
    // leads to it (open: its tail still to read) through the place of its
    // parent, which an earlier setter was given and the program kept
    enum class setter_does : uint8_t { drops_given, lets_go_of_parent };

    struct read_state {
        setter_does what = setter_does::drops_given;
        bool armed = false;
        held_link* parent = nullptr;   // the victim's parent, as its id's setter was given it
        int dead_before = 0;
        int seen_dead = -1;
    };
    read_state rs;

    void collected() {
        collector::force_collect(true);
        rs.seen_dead = victims_dead.load() - rs.dead_before;
    }

    // The id through a setter; next through one (drops_given) or in its
    // member's place, where the reader makes the link (lets_go_of_parent)
    mapper<held_link> link_mapper(setter_does what) {
        auto set_id = [](held_link& l, int64_t v) {
            l.id = v;
            l.watched = v == Victim;
            if (v == Victim - 1) {
                rs.parent = &l;
            }
            if (v == Trigger && rs.armed && rs.what == setter_does::lets_go_of_parent) {
                rs.armed = false;
                rs.parent->next.reset();
                collected();
            }
        };
        auto get_id = [](const held_link& l) { return l.id; };
        if (what == setter_does::lets_go_of_parent) {
            return mapper<held_link>({
                {"id", set_id, get_id},
                {"next", &held_link::next, &held_link::next},
                {"tail", &held_link::tail, &held_link::tail},
            });
        }
        return mapper<held_link>({
            {"id", set_id, get_id},
            {"next",
             [](held_link& l, const tracked_ptr<held_link>& v) {
                 if (l.id == Victim - 1 && rs.armed) {
                     rs.armed = false;
                     collected();
                     return;
                 }
                 l.next = v;
             },
             [](const held_link& l) { return l.next; }},
            {"tail", &held_link::tail, &held_link::tail},
        });
    }

    // The chain's text, links 0 to Links - 1, each tail 1000 + its id
    std::string link_text() {
        std::string t;
        for (int64_t i = 0; i < Links; ++i) {
            t += "{\"id\":" + std::to_string(i) + ",\"next\":";
        }
        t += "null";
        for (int64_t i = Links; i-- > 0;) {
            t += ",\"tail\":" + std::to_string(1000 + i) + "}";
        }
        return t;
    }

    // The links read and their tails, as text: "0:1000 1:1001 ..."
    std::string shape(const held_link& l) {
        std::string s;
        for (const held_link* p = &l; p; p = p->next.get()) {
            s += std::to_string(p->id) + ":" + std::to_string(p->tail) + " ";
        }
        return s;
    }

    struct read_outcome {
        std::string shape;       // or the error's words
        int seen_dead = -1;
        int dead_after = -1;
    };

    template<class Read>
    SGCL_NOINLINE read_outcome run(setter_does what, Read read) {
        read_outcome o;
        off_frame([&] {
            rs = read_state{what, true, nullptr, victims_dead.load(), -1};
            o.shape = read();
            o.seen_dead = rs.seen_dead;
            rs.armed = false;
            rs.parent = nullptr;
        });
        collector::force_collect(true);
        o.dead_after = victims_dead.load() - rs.dead_before;
        return o;
    }
}

// The readers by frames, the program's setters run while they read: a
// setter that drops the value it was given (read whole: nothing of it is
// read again) and collects, and one that lets go of the pointer leading to
// a link whose fields are still to read, through its parent's place, which
// the program kept from an earlier setter. By frames from the first level
// (the hook) and below the calls' 32 levels, from the text (parse<T>) and
// from the document (as<T>): the open link is held until its fields are
// read, a dropped one is let go of once its setter returns
TEST(JsonTyped_Tests, FramesReadersHoldWhatTheProgramLetsGoOf) {
    using namespace frames_typed;
    using namespace held_while_read;
    const std::string text = link_text();
    std::string cut;   // the links before the victim, the chain the program left
    for (int64_t i = 0; i < Victim; ++i) {
        cut += std::to_string(i) + ":" + std::to_string(1000 + i) + " ";
    }
    auto outcome_of = [](const expected<held_link, json::error>& r) {
        return r ? shape(*r) : "error " + std::string(r.error().message().as_string_view());
    };
    for (bool from_first : {true, false}) {
        walks_by_frames hook(from_first);
        for (bool from_text : {true, false}) {
            auto read_with = [&](const mapper<held_link>& m) {
                return [&text, &m, from_text, &outcome_of]() -> std::string {
                    if (from_text) {
                        return outcome_of(json::parse(sgcl::string_view(text), m));
                    }
                    const auto doc = json::parse(sgcl::string_view(text));
                    return doc ? outcome_of(doc->as(m)) : "error";
                };
            };
            const mapper<held_link> drops = link_mapper(setter_does::drops_given);
            const mapper<held_link> lets_go = link_mapper(setter_does::lets_go_of_parent);
            const read_outcome dropped = run(setter_does::drops_given, read_with(drops));
            EXPECT_EQ(dropped.shape, cut) << from_first << " " << from_text;
            EXPECT_EQ(dropped.seen_dead, 0) << from_first << " " << from_text << ": the value died while its setter ran";
            EXPECT_EQ(dropped.dead_after, 1) << from_first << " " << from_text;
            const read_outcome parent = run(setter_does::lets_go_of_parent, read_with(lets_go));
            EXPECT_EQ(parent.seen_dead, 0) << from_first << " " << from_text << ": the link died while its fields were read";
            EXPECT_EQ(parent.shape, cut) << from_first << " " << from_text;
            EXPECT_EQ(parent.dead_after, 1) << from_first << " " << from_text;
        }
    }
}

// The frames' memory a level, by frames from the first level (the hook):
// the reader's frame of a record's depth and the walk's frame, beside the
// value read
TEST(JsonTyped_Tests, FramesMemoryIsLinearInTheDepth) {
    using namespace frames_typed;
    walks_by_frames hook(true);
    json::options o;
    o.max_depth = 1 << 20;
    linear_in("memory_parse", [](size_t n) { return chain_text(n); },
           [&](const std::string& text) { return json::parse<typed::node>(sgcl::string_view(text), o).has_value(); },
           FramesMemoryFromText);
    linear_in("memory_as", [&](size_t n) {
               const std::string text = chain_text(n);
               auto j = json::parse(sgcl::string_view(text), o);
               return j ? *j : json();
           },
           [&](const json& j) { return j.as<typed::node>(o).has_value(); },
           FramesMemory);
    linear_in("memory_stringify", [](size_t n) { return chain_of(n); },
           [](const tracked_ptr<typed::node>& c) { return json::stringify(*c).has_value(); },
           FramesMemoryWritten);
}

// ---------------------------------------------------------------- as<T> and a field's constraints

namespace as_constraints {
    using namespace sgcl;
    using namespace sgcl::encoding;

    // every kind of constraint, of a field in place, and one through a
    // setter (checked on the value before the setter is given it)
    struct bounded {
        int32_t n = 0;
        string s;
        string code;
        vector<int32_t> list;
        string pick;
        int32_t set_n = 0;
    };

    // calls: the setter's calls counted (a plain int of the test's frame)
    mapper<bounded> bounded_mapper(int* calls) {
        return mapper<bounded>({
            {"n", &bounded::n, &bounded::n, {.min = 0, .max = 9}},
            {"s", &bounded::s, &bounded::s, {.min_length = 2, .max_length = 4}},
            {"code", &bounded::code, &bounded::code, {.pattern = "^[a-z]+$"}},
            {"list", &bounded::list, &bounded::list, {.max_length = 2}},
            {"pick", &bounded::pick, &bounded::pick, {.one_of = {"a", "b"}}},
            {"set_n",
             [calls](bounded& b, int32_t v) {
                 b.set_n = v;
                 ++*calls;
             },
             [](const bounded& b) { return b.set_n; }, {.min = 1}},
        });
    }

    // what a read gives, as plain data
    struct outcome {
        bool ok = false;
        errc code{};
        std::string path;
        std::string message;
    };

    template<class T>
    outcome of(const expected<T, json::error>& r) {
        outcome o;
        o.ok = r.has_value();
        if (!r) {
            o.code = r.error().code();
            o.path = std::string(r.error().path().as_string_view());
            o.message = std::string(r.error().message().as_string_view());
        }
        return o;
    }
}

// json::as<T> checks a field's constraints as json::parse<T> does: the
// same code, path and words (the DOM has no place: offset 0), a setter's
// value checked before the setter is given it; by calls and by frames (the
// hook). On the old code as<T> took every one of these values
TEST(JsonTyped_Tests, AsChecksTheConstraintsAsParseDoes) {
    using namespace as_constraints;
    using namespace frames_typed;
    int calls = 0;
    const auto m = bounded_mapper(&calls);
    const char* good = R"({"n": 3, "s": "abc", "code": "xy", "list": [1], "pick": "a", "set_n": 2})";
    const char* broken[] = {
        R"({"n": 10})",
        R"({"n": -1})",
        R"({"s": "a"})",
        R"({"s": "abcde"})",
        R"({"code": "X1"})",
        R"({"list": [1, 2, 3]})",
        R"({"pick": "c"})",
        R"({"set_n": 0})",
    };
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        const char* how = frames ? "frames" : "calls";
        {
            auto dom = json::parse(sgcl::string_view(good));
            ASSERT_TRUE(dom);
            calls = 0;
            auto r = dom->as(m);
            ASSERT_TRUE(r) << how << ": " << r.error().message().as_string_view();
            EXPECT_EQ(r->n, 3) << how;
            EXPECT_EQ(r->set_n, 2) << how;
            EXPECT_EQ(calls, 1) << how;
        }
        for (const char* text : broken) {
            const outcome parsed = of(json::parse(sgcl::string_view(text), m));
            ASSERT_FALSE(parsed.ok) << how << " " << text;
            EXPECT_EQ(parsed.code, errc::invalid_value) << how << " " << text;
            auto dom = json::parse(sgcl::string_view(text));
            ASSERT_TRUE(dom);
            calls = 0;
            const outcome read = of(dom->as(m));
            EXPECT_FALSE(read.ok) << how << " " << text;
            EXPECT_EQ(read.code, parsed.code) << how << " " << text;
            EXPECT_EQ(read.path, parsed.path) << how << " " << text;
            // the words after the place: parse<T>'s message begins with its offset
            const std::string tail = parsed.message.substr(parsed.message.find(": ") + 2);
            EXPECT_NE(read.message.find(tail), std::string::npos) << how << " " << text << ": " << read.message << " / " << parsed.message;
            EXPECT_EQ(calls, 0) << how << " " << text;   // a refused value reaches no setter
        }
    }
}
