//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of math (DESIGN 962, 965): parse, the literal constructors,
// money::from_text and the graph's lookups only read their text and take a
// string_view, so every text a caller holds passes as it is, and a text built
// per call (a document node, a class with as_string() alone) passes through
// its as_string(), spelled at the call. A literal constructor refuses a null
// pointer, which a string_view takes in C++20; a literal 0 is still the
// integer of the types that have one (decimal, rational, big_integer,
// big_float) and refused by the others (money, matrix). graph::add keeps its
// node's name and keeps const string&.
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <sgcl/math/math.h>
#include <sgcl/math/money.h>
#include <tests/common/text_kinds.h>
#include <tests/types.h>

#include <string>
#include <string_view>

namespace {
    using math::big_float;
    using math::big_integer;
    using math::decimal;
    using math::matrix;
    using math::money;
    using math::rational;

    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "12.50";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("12.50"); }
    };

    template<class A>
    concept Parses = requires(const A& a) {
        decimal::parse(a); decimal(a); rational::parse(a); rational(a); big_integer::parse(a); big_integer(a);
        big_integer::parse(a, 16); big_integer(a, 16); big_float::parse(a); big_float::parse(a, 128); big_float(a);
        money::parse(a); money(a); money::from_text(a); matrix::parse(a); matrix(a);
    };

    template<class A>
    concept LooksUp = requires(const math::graph& g, math::topological_sorter& s, const A& a) {
        g.contains(a); g.predecessors(a); g.successors(a); s.done(a);
    };

    template<class A>
    concept Adds = requires(math::graph& g, const A& a) { g.add(a); };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // The texts a kept form (const string&) takes: every text above but a
    // view, whose copy the call spells, string(v) (DESIGN 985)
    template<template<class> class C>
    constexpr bool every_kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                                  && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct PA { static constexpr bool value = Parses<A>; };
    template<class A> struct LU { static constexpr bool value = LooksUp<A>; };
    template<class A> struct AD { static constexpr bool value = Adds<A>; };

    template<class T>
    concept FromZero = requires { T(0); };

    template<class T>
    concept FromNull = requires { T(nullptr); };

    template<class T>
    concept FromNullWithBase = requires { T(nullptr, 16); };

    template<class G>
    concept AddsNull = requires(G& g) { g.add(nullptr); };

    template<class D>
    concept ParsesNode = requires(const D& j) { decimal::parse(j); };
}

TEST(MathTextForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<PA> && every_text<LU>);
    static_assert(!Parses<Built> && !LooksUp<Built>);
    static_assert(!Parses<int*> && !LooksUp<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!ParsesNode<encoding::json>);
    static_assert(requires(const encoding::json& j) { decimal::parse(j.as_string()); money::parse(j.as_string()); });
    encoding::json j = encoding::json::parse(R"({"price": "12.50", "cost": "12.50 PLN"})").value();
    EXPECT_EQ(value_of(decimal::parse(j["price"].as_string())), decimal("12.50"));
    EXPECT_EQ(value_of(money::parse(j["cost"].as_string())), money("12.50 PLN"));
    EXPECT_EQ(value_of(decimal::parse(Built().as_string())), decimal(Viewed()));
}

// graph::add keeps the name: const string&, every text as before (a string of
// a text built per call, implicitly) but a view, spelled string(v) (DESIGN
// 985), no null pointer
TEST(MathTextForms_Tests, KeptFormsStayStrings) {
    static_assert(every_kept_text<AD> && Adds<Built>);
    static_assert(!Adds<std::string_view> && requires(math::graph& g, std::string_view v) { g.add(string(v)); });
    static_assert(!AddsNull<math::graph>);
}

TEST(MathTextForms_Tests, EveryKindReadsAlike) {
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("-12.50e3", [](const auto& t) { return value_of(decimal::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("-12.50e3", [](const auto& t) { return decimal(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("-3/4", [](const auto& t) { return value_of(rational::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("-3/4", [](const auto& t) { return rational(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("7fffffffffffffffff", [](const auto& t) { return value_of(big_integer::parse(t, 16)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("123456789012345678901234567890", [](const auto& t) { return big_integer(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("0x1.8p3", [](const auto& t) { return value_of(big_float::parse(t, 128)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("1.5", [](const auto& t) { return big_float(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("12.50 PLN", [](const auto& t) { return value_of(money::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("12.50 PLN", [](const auto& t) { return money(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("12.50 PLN", [](const auto& t) { return *money::from_text(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("[[1, 2], [3, 4]]", [](const auto& t) { return value_of(matrix::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("[[1, 2], [3, 4]]", [](const auto& t) { return matrix(t); }));
    math::graph g;
    g.add(string("b"), {string("a")});
    g.add(string("c"), {string("b")});
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("b", [&](const auto& n) { return g.contains(n); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("b", [&](const auto& n) { return g.predecessors(n); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("b", [&](const auto& n) { return g.successors(n); }));
    EXPECT_FALSE(g.contains(string_view("d")));
    EXPECT_EQ(g.predecessors(string_view("b")), vector<string>{string("a")});
    // done(): each kind hands the node over once; one done twice is the program's mistake, as before
    sgcl_test::each_text_and_view("a", [&](const auto& n) {
        auto s = value_of(math::topological_sorter::of(g));
        EXPECT_EQ(s.ready(), vector<string>{string("a")});
        s.done(n);
        EXPECT_EQ(s.ready(), vector<string>{string("b")});
        EXPECT_THROW(s.done(n), std::invalid_argument);
        return 0;
    });
}

// A literal constructor refuses a null pointer; a literal 0 is the integer's
// where the type has one (decimal(0) is zero, as before) and refused where it
// has none (money, matrix), as it was before the view
TEST(MathTextForms_Tests, LiteralConstructorsRefuseNull) {
    static_assert(!FromNull<decimal> && !FromNull<rational> && !FromNull<big_integer> && !FromNull<big_float>);
    static_assert(!FromNull<money> && !FromNull<matrix> && !FromNullWithBase<big_integer>);
    static_assert(FromZero<decimal> && FromZero<rational> && FromZero<big_integer> && FromZero<big_float>);
    static_assert(!FromZero<money> && !FromZero<matrix>);
    EXPECT_EQ(decimal(0), decimal(int64_t(0)));
    EXPECT_EQ(decimal(0).scale(), 0);
    EXPECT_EQ(rational(0), rational(int64_t(0)));
    EXPECT_EQ(big_integer(0), big_integer(int64_t(0)));
    EXPECT_EQ(big_float(0), big_float(int64_t(0)));
    EXPECT_EQ(decimal(0), decimal("0"));
    static_assert(requires { decimal("1.5"); decimal(string("1.5")); money("1 PLN"); money(string("1 PLN")); matrix("[]"); matrix(string("[]")); });
    static_assert(requires { rational("1/2"); big_integer("ff", 16); big_float("1.5"); big_float(string("1.5")); });
    // explicit, as before: no text becomes a value silently
    static_assert(!std::is_convertible_v<string_view, decimal> && !std::is_convertible_v<const char*, money>);
    static_assert(!std::is_convertible_v<string_view, matrix> && !std::is_convertible_v<const char*, big_integer>);
    // a bool is still no number (its deleted template keeps a literal off it)
    static_assert(!std::is_constructible_v<decimal, bool> && !std::is_constructible_v<big_integer, bool>);
}
