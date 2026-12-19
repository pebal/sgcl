//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What office::cell_value was made of before its constructor of bool took a
// bool alone (DESIGN 1456, item 3) and still is: a literal and a const char*
// make a text, a string a text, an integer of every width an integer (one
// past INT64_MAX a number), and nullptr is taken by the constructor of a
// const char*, as the rule that a conversion of std::nullptr_t to bool ranks
// below the others chose before. Those rows are the same on both sides of
// the package (pitfall 15).
//
// A class whose implicit conversion picks bool among the arithmetic and the
// pointer types (std::vector<bool>::reference, std::atomic<bool>, a bitset's
// reference, every shape of tests/common/bool_classes.h) is refused (DESIGN
// 1456): the program writes bool(x). Before the package it made TRUE or
// FALSE. These rows hold on the new code alone; the conversions to bool not
// spelled operator bool (bool&, const bool&, const bool) passed round 2's
// refusal, which asked for that name, and are red on its code (8235d59c1).
// A class converting to double that a choice between bool and double does
// not take as a double (an int, an enumeration, long double, an int and a
// double) did not compile at the merge base (71b45b4ef), where cell_value's
// constructors of bool and of double took it alike, and does not now; round
// 2 made a number of it through the double, and these rows are red there
// too. A class converting to a float or a double makes a number, a
// conversion template to every type an integer (through its conversion to
// cell_value), as at the merge base; a class converting to a pointer that is
// no text of char made TRUE there and is refused since the bool alone (item
// 3), as the pointer itself is. A class converting to a const char* (which
// converts to bool too) makes a text, and so do a text of the program's and
// an expected of a string; a class derived from cell_value with an operator
// bool of its own, and cell_value itself, are copied; on both sides.
#include <tests/common/bool_classes.h>
#include <tests/office/common.h>

#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

using namespace sgcl;

namespace {
    using office::cell_value;

    static_assert(std::is_constructible_v<cell_value, decltype("text")>);
    static_assert(std::is_constructible_v<cell_value, const char*>);
    static_assert(std::is_constructible_v<cell_value, const string&>);
    static_assert(std::is_constructible_v<cell_value, int>);
    static_assert(std::is_constructible_v<cell_value, int64_t>);
    static_assert(std::is_constructible_v<cell_value, uint64_t>);
    static_assert(std::is_constructible_v<cell_value, double>);
    static_assert(std::is_constructible_v<cell_value, std::nullptr_t>);
    static_assert(std::is_constructible_v<cell_value, bool>);
    static_assert(!std::is_nothrow_constructible_v<cell_value, std::nullptr_t>);   // the const char* one's
    static_assert(std::is_nothrow_constructible_v<cell_value, bool>);

    using sgcl_test::a_text;

    static_assert(!std::is_constructible_v<cell_value, std::vector<bool>::reference>);
    static_assert(!std::is_constructible_v<cell_value, const std::vector<bool>::reference&>);
    static_assert(!std::is_constructible_v<cell_value, std::atomic<bool>&>);
    static_assert(!std::is_constructible_v<cell_value, const std::atomic<bool>&>);
    static_assert(!std::is_constructible_v<cell_value, std::bitset<8>::reference>);
    static_assert(!std::is_convertible_v<std::vector<bool>::reference, cell_value>);
    static_assert(std::is_convertible_v<a_text, bool>);   // through its pointer: still no class of bool
    static_assert(std::is_constructible_v<cell_value, a_text>);   // directly: two user conversions do not copy-initialize

    static_assert(sgcl_test::refuses_every_bool_class<cell_value>);
    static_assert(sgcl_test::keeps_the_routes_of_its_own<cell_value>);

    // The conversions that pick another type, or none: as at the merge base
    using namespace sgcl_test;
    static_assert(refuses_as_before<cell_value>);
    static_assert(refuses_a_pointer_class<cell_value>);
    static_assert(refused_in_every_form<cell_value, int_flag>);
    static_assert(refused_in_every_form<cell_value, enum_flag>);
    static_assert(refused_in_every_form<cell_value, long_double_flag>);
    static_assert(refused_in_every_form<cell_value, int_and_double_flag>);
    static_assert(taken_directly<cell_value, double_flag>);
    static_assert(std::is_constructible_v<cell_value, any_flag&>);
    static_assert(std::is_constructible_v<cell_value, const any_flag&>);
    static_assert(std::is_constructible_v<cell_value, any_flag>);
    static_assert(std::is_convertible_v<any_flag&, cell_value>);
    static_assert(std::is_convertible_v<any_flag, cell_value>);

    // An expected of an int converts to a cell through its value, as a
    // catch-all conversion does (it converts to double too)
    using int_or_error = expected<int, office::error>;
    static_assert(std::is_convertible_v<int_or_error&, cell_value>);
    static_assert(std::is_convertible_v<const int_or_error&, cell_value>);
    static_assert(std::is_convertible_v<int_or_error, cell_value>);

    // An expected of a string converts to a cell through its value (its
    // operator bool is explicit, its operator U never bool)
    using text_or_error = expected<string, office::error>;
    static_assert(std::is_convertible_v<text_or_error&, cell_value>);
    static_assert(std::is_convertible_v<const text_or_error&, cell_value>);
    static_assert(std::is_convertible_v<text_or_error, cell_value>);
}

TEST(OfficeBoolAloneTable, TheRoutesOfTheirOwnMakeWhatTheyMadeBefore) {
    sgcl_test::a_mutable_text m;
    EXPECT_EQ(cell_value(m).text(), "converted");
    const sgcl_test::own_text t;
    EXPECT_EQ(cell_value(t).type(), cell_value::kind::text);
    EXPECT_EQ(cell_value(t).text(), "own");
    // a class derived from cell_value is copied as one, its operator bool
    // not asked
    sgcl_test::derived_mutable_flag<cell_value> d(int64_t(7));
    EXPECT_EQ(cell_value(d).type(), cell_value::kind::integer);
    EXPECT_EQ(cell_value(d).integer(), 7);
    const sgcl_test::derived_flag<cell_value> dc(1.5);
    EXPECT_EQ(cell_value(dc).type(), cell_value::kind::number);
    cell_value c(string("c"));
    cell_value copy(c);
    EXPECT_EQ(copy.text(), "c");
    text_or_error e = string("e");
    cell_value ce = e;
    EXPECT_EQ(ce.type(), cell_value::kind::text);
    EXPECT_EQ(ce.text(), "e");
}

TEST(OfficeBoolAloneTable, TheOtherConversionsMakeWhatTheMergeBaseMade) {
    using namespace sgcl_test;
    EXPECT_TRUE((makes_in_every_form<cell_value, double_flag>(cell_value::kind::number)));
    EXPECT_EQ(cell_value(double_flag{}).number(), 1.5);
    EXPECT_TRUE((makes_in_every_form<cell_value, any_flag>(cell_value::kind::integer)));
    any_flag any;
    cell_value c = any;
    EXPECT_EQ(c.integer(), 1);
    int_or_error e = 2;
    cell_value ce = e;
    EXPECT_EQ(ce.type(), cell_value::kind::integer);
    EXPECT_EQ(ce.integer(), 2);
}

TEST(OfficeBoolAloneTable, AClassConvertingToATextMakesAText) {
    const a_text t;
    EXPECT_EQ(office::cell_value(t).type(), office::cell_value::kind::text);
    EXPECT_EQ(office::cell_value(t).text(), "converted");
    std::vector<bool> flags{true};
    EXPECT_EQ(office::cell_value(bool(flags[0])).type(), office::cell_value::kind::boolean);
}

TEST(OfficeBoolAloneTable, CellValueTakesWhatItTookBefore) {
    const char* p = "pointer";
    EXPECT_EQ(office::cell_value("text").type(), office::cell_value::kind::text);
    EXPECT_EQ(office::cell_value("text").text(), "text");
    EXPECT_EQ(office::cell_value(p).type(), office::cell_value::kind::text);
    EXPECT_EQ(office::cell_value(string("s")).type(), office::cell_value::kind::text);
    EXPECT_EQ(office::cell_value(0).type(), office::cell_value::kind::integer);
    EXPECT_EQ(office::cell_value(int64_t(-2)).integer(), -2);
    EXPECT_EQ(office::cell_value(uint64_t(3)).integer(), 3);
    EXPECT_EQ(office::cell_value(uint64_t(INT64_MAX) + 1).type(), office::cell_value::kind::number);
    EXPECT_EQ(office::cell_value(1.5).type(), office::cell_value::kind::number);
    EXPECT_EQ(office::cell_value(true).type(), office::cell_value::kind::boolean);
    EXPECT_FALSE(office::cell_value(false).boolean());
}
