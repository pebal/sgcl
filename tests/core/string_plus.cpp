//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// string's operator+ with a piece of text (DESIGN 984): a slice<const CharT>
// (string_slice for char) with a string, a slice, an array, a pointer and a
// character, either side first, for every character type; the result a new
// string of the two texts' characters, the slice read through its view and
// its owner not kept. At compile time, both ways: every call that compiled
// before compiles unchanged and gives a string, the new forms compile, and
// nullptr and a literal 0 are refused on either side (they reached the view
// forms through const char* before, a read of a null C string). The expected
// texts are the two operands' characters written one after the other, by hand.
#include <tests/types.h>

#include <concepts>
#include <cstddef>
#include <string>
#include <string_view>

using namespace sgcl;

namespace {
    // A text of the program's with an as_slice() of its own, and one built on
    // each call (as_string() alone)
    struct Kept : mixin::text<Kept> {
        using families = sgcl::families<family::text>;
        string_slice piece;
        string_slice as_slice() const noexcept { return piece; }
    };

    struct Built : mixin::text<Built> {
        using families = sgcl::families<family::text>;
        int n = 0;
        string as_string() const { return to_string(n); }
    };

    template<class A, class B, class R = string>
    concept AddsTo = requires(A a, B b) { { a + b } -> std::same_as<R>; };

    template<class A, class B>
    concept Adds = requires(A a, B b) { a + b; };

    // Both orders
    template<class A, class B, class R = string>
    concept AddsBoth = AddsTo<A, B, R> && AddsTo<B, A, R>;

    template<class A, class B>
    concept AddsEither = Adds<A, B> || Adds<B, A>;

    // A null pointer constant on either side: dependent on T, so a refusal is
    // an answer, not an error
    template<class T> concept AddsNullAfter = requires(T t) { t + nullptr; };
    template<class T> concept AddsNullBefore = requires(T t) { nullptr + t; };
    template<class T> concept AddsZeroAfter = requires(T t) { t + 0; };
    template<class T> concept AddsZeroBefore = requires(T t) { 0 + t; };
    template<class T> concept AddsNullConstant = AddsNullAfter<T> || AddsNullBefore<T> || AddsZeroAfter<T> || AddsZeroBefore<T>;

    using Literal = const char (&)[5];
}

// What compiled before compiles unchanged, a string in both orders
static_assert(AddsTo<string, string>);
static_assert(AddsBoth<string, std::string>);
static_assert(AddsBoth<string, std::string_view>);
static_assert(AddsBoth<string, Literal>);
static_assert(AddsBoth<string, const char*>);
static_assert(AddsBoth<string, char*>);
static_assert(AddsBoth<string, char>);
static_assert(AddsBoth<string, Kept>);           // through its view, as before
static_assert(AddsBoth<string, slice<char>>);     // a slice of chars that write: through its view, as before
static_assert(!AddsEither<string, Built>);       // no view: as before, spelled string(b) or b.as_string()

// The new forms: a piece of text with each
static_assert(AddsBoth<string, string_slice>);
static_assert(AddsTo<string_slice, string_slice>);
static_assert(AddsBoth<string_slice, Literal>);
static_assert(AddsBoth<string_slice, const char*>);
static_assert(AddsBoth<string_slice, char*>);
static_assert(AddsBoth<string_slice, char>);
static_assert(AddsBoth<u16string, slice<const char16_t>, u16string>);
static_assert(AddsTo<slice<const char16_t>, slice<const char16_t>, u16string>);
static_assert(AddsBoth<slice<const char16_t>, const char16_t (&)[3], u16string>);
static_assert(AddsBoth<slice<const char16_t>, const char16_t*, u16string>);
static_assert(AddsBoth<slice<const char16_t>, char16_t, u16string>);
static_assert(AddsBoth<slice<const char32_t>, char32_t, u32string>);
static_assert(AddsBoth<slice<const char8_t>, char8_t, u8string>);
static_assert(AddsBoth<slice<const wchar_t>, wchar_t, wstring>);

// Not given by DESIGN 984, as before: a slice with a view, a std::string or
// a text of the program's (no string to deduce the character type from)
static_assert(!AddsEither<string_slice, std::string_view>);
static_assert(!AddsEither<string_slice, std::string>);
static_assert(!AddsEither<string_slice, Kept>);

// No character of another type, no int, no slice of elements that are not
// characters
static_assert(!AddsEither<string_slice, char32_t>);
static_assert(!AddsEither<string_slice, char16_t>);
static_assert(!AddsEither<string_slice, int>);
static_assert(!AddsEither<string, int>);
static_assert(!AddsEither<slice<const int>, int>);
static_assert(!AddsEither<string_slice, slice<const char16_t>>);

// No text: nullptr and a literal 0, on either side, of a string and a slice
static_assert(!AddsNullAfter<string>);
static_assert(!AddsNullBefore<string>);
static_assert(!AddsZeroAfter<string>);
static_assert(!AddsZeroBefore<string>);
static_assert(!AddsNullConstant<u16string>);
static_assert(!AddsNullConstant<string_slice>);
static_assert(!AddsNullConstant<slice<const char16_t>>);
static_assert(AddsZeroAfter<int>);   // the concept answers yes where + takes a 0

namespace {
    // The object a result was made in differs from both operands', and from
    // none (a non-empty result has one)
    void expect_new_object(const string& r, const void* a, const void* b) {
        EXPECT_NE(r.object(), nullptr);
        EXPECT_NE(r.object(), a);
        EXPECT_NE(r.object(), b);
    }
}

TEST(StringPlus_Tests, APieceWithEachFormInBothOrders) {
    string path = string(std::string("photos/a.jpeg"));
    string_slice stem = path.substr(7, 1);   // "a"
    ASSERT_EQ(stem, "a");
    const void* owner = path.object();
    string ext = string(std::string(".jpg"));
    char chars[5] = {'.', 'j', 'p', 'g', '\0'};
    const char* cp = chars;
    char* p = chars;

    string r = stem + ext;
    EXPECT_EQ(r, "a.jpg");
    expect_new_object(r, owner, ext.object());
    r = ext + stem;
    EXPECT_EQ(r, ".jpga");
    expect_new_object(r, owner, ext.object());
    r = stem + ".jpg";
    EXPECT_EQ(r, "a.jpg");
    expect_new_object(r, owner, nullptr);
    r = ".jpg" + stem;
    EXPECT_EQ(r, ".jpga");
    r = stem + cp;
    EXPECT_EQ(r, "a.jpg");
    r = cp + stem;
    EXPECT_EQ(r, ".jpga");
    r = stem + p;
    EXPECT_EQ(r, "a.jpg");
    r = p + stem;
    EXPECT_EQ(r, ".jpga");
    r = stem + '!';
    EXPECT_EQ(r, "a!");
    EXPECT_EQ(r.size(), 2u);
    expect_new_object(r, owner, nullptr);
    r = '!' + stem;
    EXPECT_EQ(r, "!a");

    string_slice dir = path.substr(0, 6);   // "photos"
    r = dir + stem;
    EXPECT_EQ(r, "photosa");
    EXPECT_EQ(r.size(), 7u);
    expect_new_object(r, owner, nullptr);
    r = stem + dir;
    EXPECT_EQ(r, "aphotos");

    // the slice is read as far as it goes, not to the end of its string
    EXPECT_EQ(path.substr(0, 1) + path.substr(8, 1), "p.");
}

TEST(StringPlus_Tests, AnArrayStopsAtItsNulOrItsEnd) {
    string path = string(std::string("x/abc"));
    string_slice piece = path.substr(2);   // "abc"
    char brim[3] = {'d', 'e', 'f'};        // no NUL: read to its end
    char early[4] = {'g', '\0', 'h', 'i'};  // read to its NUL
    EXPECT_EQ(piece + brim, "abcdef");
    EXPECT_EQ(brim + piece, "defabc");
    EXPECT_EQ(piece + early, "abcg");
    EXPECT_EQ(early + piece, "gabc");
}

TEST(StringPlus_Tests, EmptyOperands) {
    string text = string(std::string("abc"));
    string_slice whole = text.substr(0);
    string_slice none = text.substr(3);   // empty: no owner
    EXPECT_FALSE(none.owner());
    string_slice nothing;

    // one side empty: the same characters in a new object, never the other
    // operand's (a + "" as the view forms make it)
    string r = whole + "";
    EXPECT_EQ(r, "abc");
    expect_new_object(r, text.object(), nullptr);
    r = "" + whole;
    EXPECT_EQ(r, "abc");
    expect_new_object(r, text.object(), nullptr);
    r = text + none;
    EXPECT_EQ(r, "abc");
    expect_new_object(r, text.object(), nullptr);
    r = nothing + text;
    EXPECT_EQ(r, "abc");
    expect_new_object(r, text.object(), nullptr);
    r = whole + nothing;
    EXPECT_EQ(r, "abc");
    expect_new_object(r, text.object(), nullptr);
    EXPECT_EQ(nothing + 'x', "x");
    EXPECT_EQ('x' + none, "x");

    // both empty: the empty string, no object
    r = nothing + none;
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.object(), nullptr);
    r = nothing + "";
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.object(), nullptr);
    r = string() + nothing;
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.object(), nullptr);
    const char* empty_c = "";
    EXPECT_EQ((empty_c + none).object(), nullptr);
}

TEST(StringPlus_Tests, APieceOfTheStringOnEitherSide) {
    string s = string(std::string("abcdef"));
    // the same object on both sides, and a piece of it beside it
    EXPECT_EQ(s + s.substr(2), "abcdefcdef");
    EXPECT_EQ(s.substr(0, 2) + s, "ababcdef");
    EXPECT_EQ(s.substr(1, 2) + s.substr(1, 2), "bcbc");
    EXPECT_EQ(s.substr(0) + s.substr(0), "abcdefabcdef");
    // overlapping pieces
    EXPECT_EQ(s.substr(0, 4) + s.substr(2), "abcdcdef");
    // the result assigned over the string it read
    s = s.substr(3) + s;
    EXPECT_EQ(s, "defabcdef");
}

TEST(StringPlus_Tests, APieceOutlivesItsStringsVariable) {
    string_slice piece;
    {
        string owner = string(std::string("held/only/by/the/piece.jpeg"));
        piece = owner.substr(17, 5);   // "piece"
    }
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    ASSERT_TRUE(piece.owner());
    string r = piece + ".jpg";
    EXPECT_EQ(r, "piece.jpg");
    EXPECT_NE(r.object(), piece.owner().get());
    // a slice moved from keeps its value (a move of a slice is its copy)
    string_slice moved = std::move(piece);
    EXPECT_EQ(piece + "", "piece");
    EXPECT_EQ(moved + piece, "piecepiece");
}

TEST(StringPlus_Tests, ATextOfTheProgramAsBefore) {
    string s = string(std::string("xyz"));
    Kept k;
    k.piece = s.substr(1);   // "yz"
    EXPECT_EQ(s + k, "xyzyz");
    EXPECT_EQ(k + s, "yzxyz");
    EXPECT_EQ(k.as_slice() + "!", "yz!");
    Built b;
    b.n = 42;
    EXPECT_EQ(s + b.as_string(), "xyz42");
    EXPECT_EQ(b.as_string() + s, "42xyz");
    EXPECT_EQ(s + std::string_view("view"), "xyzview");
    EXPECT_EQ(std::string("std") + s, "stdxyz");
}

namespace {
    template<class CharT>
    basic_string<CharT> text_of(std::string_view ascii) {
        std::basic_string<CharT> t;
        for (char c : ascii) {
            t.push_back(CharT(c));
        }
        return basic_string<CharT>(t);
    }

    template<class CharT>
    void every_form_of() {
        basic_string<CharT> s = text_of<CharT>("stem.ext");
        slice<const CharT> stem = s.substr(0, 4);
        CharT arr[3] = {CharT('.'), CharT('x'), CharT(0)};
        const CharT* cp = arr;
        CharT* p = arr;
        const CharT dot = CharT('.');
        EXPECT_EQ(stem + s, text_of<CharT>("stemstem.ext"));
        EXPECT_EQ(s + stem, text_of<CharT>("stem.extstem"));
        EXPECT_EQ(stem + stem, text_of<CharT>("stemstem"));
        EXPECT_EQ(stem + arr, text_of<CharT>("stem.x"));
        EXPECT_EQ(arr + stem, text_of<CharT>(".xstem"));
        EXPECT_EQ(stem + cp, text_of<CharT>("stem.x"));
        EXPECT_EQ(cp + stem, text_of<CharT>(".xstem"));
        EXPECT_EQ(stem + p, text_of<CharT>("stem.x"));
        EXPECT_EQ(p + stem, text_of<CharT>(".xstem"));
        EXPECT_EQ(stem + dot, text_of<CharT>("stem."));
        EXPECT_EQ(dot + stem, text_of<CharT>(".stem"));
        EXPECT_EQ((stem + dot).size(), 5u);
    }
}

TEST(StringPlus_Tests, EveryCharacterType) {
    every_form_of<char>();
    every_form_of<wchar_t>();
    every_form_of<char8_t>();
    every_form_of<char16_t>();
    every_form_of<char32_t>();
}
