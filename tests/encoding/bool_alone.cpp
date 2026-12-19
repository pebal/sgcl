//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json and plist take a bool alone (DESIGN 1456, item 3), in yaml's form: a
// constructor of bool took every pointer by the boolean conversion, so
// json(u8"text"), plist(&n) or json(function) made the boolean true, where
// the program meant a text or a mistake. Now a pointer that is not a text
// of char does not compile; a bool and what the constructors of a text, an
// integer and nullptr took construct as before (bool_alone_table.cpp, which
// builds against the old code too). This file does not build against the
// old code: its negative static_asserts hold only for the new one.
#include <tests/encoding/common.h>

#include <sgcl/encoding/json.h>
#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/yaml.h>

#include <type_traits>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    void a_function() {
    }

    // What a document of the encoding module must not take for a boolean
    template<class T>
    constexpr bool takes_no_pointer = !std::is_constructible_v<T, decltype(u8"text")>
                                   && !std::is_constructible_v<T, const char8_t*>
                                   && !std::is_constructible_v<T, int*>
                                   && !std::is_constructible_v<T, const int*>
                                   && !std::is_constructible_v<T, void*>
                                   && !std::is_constructible_v<T, void (*)()>
                                   && !std::is_constructible_v<T, decltype(a_function)&>
                                   && !std::is_convertible_v<int*, T>
                                   && !std::is_convertible_v<void*, T>
                                   && !std::is_convertible_v<void (*)(), T>;

    static_assert(std::is_constructible_v<json, bool> && std::is_convertible_v<bool, json>);
    static_assert(std::is_constructible_v<plist, bool> && std::is_convertible_v<bool, plist>);
    static_assert(std::is_constructible_v<yaml, bool> && std::is_convertible_v<bool, yaml>);
    static_assert(std::is_constructible_v<json, const bool&> && std::is_constructible_v<plist, const bool&>);

    static_assert(takes_no_pointer<json>);
    static_assert(takes_no_pointer<plist>);
    static_assert(takes_no_pointer<yaml>);   // the form the two others took
}

TEST(BoolAlone, TrueAndFalseMakeBooleans) {
    const bool flags[] = {true, false};
    for (bool b : flags) {
        json j = b;
        ASSERT_EQ(j.type(), json::kind::boolean);
        EXPECT_EQ(j.as_bool(!b), b);
        EXPECT_EQ(j.to_string(), b ? "true" : "false");

        plist p = b;
        ASSERT_EQ(p.type(), plist::kind::boolean);
        EXPECT_EQ(p.as_bool(!b), b);

        json braced{b};
        EXPECT_EQ(braced.type(), json::kind::boolean);
        plist list = plist::array({b, !b});
        ASSERT_EQ(list.size(), 2u);
        EXPECT_EQ(list[0].as_bool(!b), b);
        EXPECT_EQ(list[1].as_bool(b), !b);
    }
}

TEST(BoolAlone, ABooleanOfAnExpressionIsABoolean) {
    int n = 3;
    json j = n > 2;
    EXPECT_EQ(j.type(), json::kind::boolean);
    EXPECT_TRUE(j.as_bool(false));
    plist p = !(n > 2);
    EXPECT_EQ(p.type(), plist::kind::boolean);
    EXPECT_FALSE(p.as_bool(true));
}
