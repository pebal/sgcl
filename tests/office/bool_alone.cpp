//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// office::cell_value takes a bool alone (DESIGN 1456, item 3), in yaml's
// form: its constructor of bool took every pointer by the boolean
// conversion, so a row's cell of u8"text" or of &n was the boolean TRUE.
// Now a pointer that is not a text of char does not compile; a bool and
// what the constructors of a text, an integer and nullptr took construct as
// before (bool_alone_table.cpp, which builds against the old code too).
// This file does not build against the old code: its negative
// static_asserts hold only for the new one.
#include <tests/office/common.h>

#include <type_traits>

using namespace sgcl;

namespace {
    void a_function() {
    }

    using office::cell_value;

    static_assert(std::is_constructible_v<cell_value, bool> && std::is_convertible_v<bool, cell_value>);
    static_assert(std::is_constructible_v<cell_value, const bool&>);
    static_assert(!std::is_constructible_v<cell_value, decltype(u8"text")>);
    static_assert(!std::is_constructible_v<cell_value, const char8_t*>);
    static_assert(!std::is_constructible_v<cell_value, int*>);
    static_assert(!std::is_constructible_v<cell_value, const int*>);
    static_assert(!std::is_constructible_v<cell_value, void*>);
    static_assert(!std::is_constructible_v<cell_value, void (*)()>);
    static_assert(!std::is_constructible_v<cell_value, decltype(a_function)&>);
    static_assert(!std::is_convertible_v<int*, cell_value> && !std::is_convertible_v<void (*)(), cell_value>);
}

TEST(OfficeBoolAlone, TrueAndFalseMakeBooleans) {
    const bool flags[] = {true, false};
    for (bool b : flags) {
        office::cell_value v = b;
        ASSERT_EQ(v.type(), office::cell_value::kind::boolean);
        EXPECT_EQ(v.boolean(), b);
        office::cell_value styled(b, office::style{.bold = true});
        EXPECT_EQ(styled.type(), office::cell_value::kind::boolean);
        EXPECT_EQ(styled.boolean(), b);
    }
    int n = 3;
    office::cell_value e = n > 2;
    EXPECT_EQ(e.type(), office::cell_value::kind::boolean);
    EXPECT_TRUE(e.boolean());
}
