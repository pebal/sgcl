//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// string's range constructor has one spelling, `string(from_range, r)`, as
// std's (DESIGN 1021 point 2, 1025): the short form `string(r)` is gone. Every
// argument that meant "copy this text" keeps its own constructor, which the
// short form's constraints excluded before as well, and builds the same
// characters: a string_view (explicit), a std::string, a slice, a char array
// (to its first NUL or its end, DESIGN 988), a literal, a const char*. A
// range of characters that is no text (a std::vector<char>, a list, a view)
// now takes from_range, the short form refused at compile time.
#include <tests/types.h>

#include <list>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Each text kind: constructible, implicitly where it was (a view only
// explicitly, DESIGN 985)
static_assert(std::is_constructible_v<string, std::string_view> && !std::is_convertible_v<std::string_view, string>);
static_assert(std::is_convertible_v<const std::string&, string>);
static_assert(std::is_convertible_v<const string_slice&, string>);
static_assert(std::is_convertible_v<const char (&)[4], string>);
static_assert(std::is_convertible_v<const char*, string>);
static_assert(std::is_convertible_v<char (&)[3], string>);
static_assert(std::is_constructible_v<u16string, std::u16string_view> && std::is_convertible_v<const std::u16string&, u16string>);
// A range of characters that is no text: from_range only
static_assert(!std::is_constructible_v<string, std::vector<char>&>);
static_assert(!std::is_constructible_v<string, const std::list<char>&>);
static_assert(!std::is_constructible_v<string, decltype(std::views::iota('a', 'd'))>);
static_assert(!std::is_constructible_v<u32string, std::vector<char32_t>&>);
static_assert(std::is_constructible_v<string, from_range_t, std::vector<char>&>);
static_assert(std::is_constructible_v<string, from_range_t, const std::list<char>&>);
static_assert(std::is_constructible_v<string, from_range_t, decltype(std::views::iota('a', 'd'))>);

TEST(StringRangeConstructor_Tests, EveryTextKindKeepsItsMeaning) {
    const std::string std_text = "text";
    const string owned = "text";
    const string_slice piece = owned.as_slice(1);
    const char array[5] = {'t', 'e', 'x', 't', '\0'};
    const char brim[2] = {'t', 'e'};   // no NUL: read to its end
    const char* pointer = "text";
    EXPECT_EQ(string(std::string_view("text")), "text");
    EXPECT_EQ(string(std_text), "text");
    EXPECT_EQ(string(piece), "ext");
    EXPECT_EQ(string(owned.as_slice()).object(), owned.object());   // a whole string's slice: the same object
    EXPECT_EQ(string(array), "text");
    EXPECT_EQ(string(brim), "te");
    EXPECT_EQ(string("text"), "text");
    EXPECT_EQ(string(pointer), "text");
    EXPECT_EQ(string(owned), "text");   // the copy
    EXPECT_EQ(string(owned).object(), owned.object());
}

TEST(StringRangeConstructor_Tests, FromRangeBuildsFromAnyRangeOfCharacters) {
    std::vector<char> chars = {'a', 'b', 'c'};
    std::list<char> listed = {'x', 'y'};
    EXPECT_EQ(string(from_range, chars), "abc");
    EXPECT_EQ(string(from_range, listed), "xy");
    EXPECT_EQ(string(from_range, std::views::iota('a', 'e')), "abcd");
    EXPECT_EQ(string(from_range, std::string_view("view")), "view");
    EXPECT_EQ(string(from_range, std::vector<char>()), "");
    EXPECT_EQ(u32string(from_range, std::u32string_view(U"ab")).size(), 2u);
}
