//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The operators of mixin::text over the contract (DESIGN 744; the P1 finding
// of the text-view review of 2026-10-25): every pair of a string, a text
// slice, a view, a literal, a pointer, a std::string and three classes of the
// program (a view, an own slice, a text built per call) compares both ways
// with one candidate — as real expressions, since a requires-expression
// hides the reversed-operator warning; the class's own == runs (string's
// hash shortcut, slice's element compare); no comparison across character
// types or with what is no text; a class with a defaulted == beside the
// provider. This file does not compile against the mixin::text of babec1616
// (the pre-existing P1: `string == name` and `name == name` ambiguous), which
// is the "fails on the old code" of the fix.
#include <tests/types.h>

#include <compare>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

using namespace sgcl;

namespace {
    struct Viewed : mixin::text<Viewed> {
        using families = sgcl::families<family::text>;
        std::string text;
        string_view as_string_view() const noexcept { return text; }
    };

    struct Kept : mixin::text<Kept> {
        using families = sgcl::families<family::text>;
        string_slice piece;
        string_slice as_slice() const noexcept { return piece; }
    };

    struct Built : mixin::text<Built> {
        using families = sgcl::families<family::text>;
        std::string text;
        string as_string() const { return string(text); }
    };

    // A class with a defaulted == of its own beside the provider: its own
    // runs (a non-template beats the provider's template), the cross-type
    // comparisons are the provider's
    struct Named : mixin::text<Named> {
        using families = sgcl::families<family::text>;
        std::string text;
        int rank = 0;
        string_view as_string_view() const noexcept { return text; }
        friend bool operator==(const Named&, const Named&) = default;
        friend std::strong_ordering operator<=>(const Named&, const Named&) = default;
    };

    // A text of the contract alone (no provider): compares with a string
    // through the string's provider, with nothing of its own
    struct Contract {
        using families = sgcl::families<family::text>;
        string_slice piece;
        string_slice as_slice() const noexcept { return piece; }
    };

    // A text built per call whose as_string() throws: the operators are
    // noexcept only where the form read on each side is, and the exception
    // reaches the caller
    struct Failing : mixin::text<Failing> {
        using families = sgcl::families<family::text>;
        string as_string() const { throw std::runtime_error("no text"); }
    };

    // The right methods, no line: no text, no comparison with a string
    struct LookAlike {
        string_view as_string_view() const noexcept { return "x"; }
        string as_string() const { return "x"; }
    };

    template<class A, class B> concept Eq = requires(const A& a, const B& b) { a == b; };
    template<class A, class B> concept Ne = requires(const A& a, const B& b) { a != b; };
    template<class A, class B> concept Ord = requires(const A& a, const B& b) { a <=> b; };
    template<class A, class B> concept Lt = requires(const A& a, const B& b) { a < b; };
}

// No comparison across character types (the wide strings are no text of the
// family; among themselves and with their view they compare), nor with what
// is no text
static_assert(!Eq<string, u32string> && !Eq<u32string, string> && !Eq<string_slice, slice<const char16_t>> && !Ord<string, u16string>);
static_assert(Eq<u16string, slice<const char16_t>> && Eq<slice<const char16_t>, u16string> && Eq<u16string, std::u16string_view> && Eq<std::u16string_view, u16string> && Eq<u32string, u32string> && Ord<u32string, u32string>);
static_assert(!Eq<Viewed, slice<const int>> && !Eq<Viewed, int> && !Eq<Built, u32string> && !Eq<string, vector<char>> && !Eq<string, LookAlike> && !Eq<LookAlike, string> && !Eq<Viewed, LookAlike>);
static_assert(!Ord<string, int> && !Eq<string, double>);
// Every pair, as a concept too (both ways)
static_assert(Eq<string, string> && Eq<string, string_slice> && Eq<string_slice, string> && Eq<string, Viewed> && Eq<Viewed, string> && Eq<string, Built> && Eq<Built, string> && Eq<string, Kept> && Eq<Kept, string>);
static_assert(Eq<string_slice, Viewed> && Eq<Viewed, string_slice> && Eq<Viewed, Kept> && Eq<Kept, Viewed> && Eq<Built, Kept> && Eq<Kept, Built> && Eq<Viewed, Viewed> && Eq<Built, Built> && Eq<Named, Named> && Eq<Named, string> && Eq<string, Named>);
static_assert(Eq<string, Contract> && Eq<Contract, string> && Eq<string_slice, Contract> && Eq<Viewed, Contract> && Eq<Contract, Viewed> && !Eq<Contract, Contract>);   // the contract alone gives no operator of its own
static_assert(Eq<string, string_view> && Eq<string_view, string> && Eq<Viewed, string_view> && Eq<string_view, Viewed> && Eq<Built, string_view> && Eq<string, std::string> && Eq<std::string, string> && Eq<Viewed, std::string> && Eq<std::string, Built>);
static_assert(Eq<string, const char*> && Eq<const char*, string> && Eq<Viewed, char*> && Eq<string, char[4]> && Eq<char[4], Viewed>);
static_assert(Ne<string, Viewed> && Ne<Viewed, string> && Lt<string, Viewed> && Lt<Viewed, string> && Ord<Built, string_view> && Ord<string_view, Built> && Ord<Named, Named>);
static_assert(std::is_same_v<decltype(std::declval<const string&>() <=> std::declval<const Viewed&>()), std::strong_ordering>);
// noexcept by the form read on each side: a string, a slice, a view, an own
// noexcept as_slice() never throw; a text built per call as its as_string()
// declares, on either side (DESIGN 744 fix round)
template<class A, class B> constexpr bool nothrow_eq = noexcept(std::declval<const A&>() == std::declval<const B&>());
template<class A, class B> constexpr bool nothrow_ord = noexcept(std::declval<const A&>() <=> std::declval<const B&>());
static_assert(nothrow_eq<string, string> && nothrow_eq<string, string_slice> && nothrow_eq<string_slice, string> && nothrow_eq<string, Viewed> && nothrow_eq<Viewed, string> && nothrow_eq<string, Kept> && nothrow_eq<Kept, string>);
static_assert(nothrow_eq<string_slice, Kept> && nothrow_eq<Kept, Viewed> && nothrow_eq<Viewed, Kept> && nothrow_eq<string, Contract> && nothrow_ord<string, string_slice> && nothrow_ord<Kept, string> && nothrow_eq<string, string_view> && nothrow_eq<Viewed, Viewed>);
static_assert(!nothrow_eq<string, Failing> && !nothrow_eq<Failing, string> && !nothrow_eq<string_slice, Failing> && !nothrow_eq<Failing, string_slice> && !nothrow_eq<Viewed, Failing> && !nothrow_eq<Failing, Viewed> && !nothrow_eq<Failing, Failing>);
static_assert(!nothrow_ord<string, Failing> && !nothrow_ord<Failing, string> && !nothrow_ord<Kept, Failing> && !nothrow_eq<string, Built> && !nothrow_eq<Built, string> && !nothrow_eq<Kept, Built> && !nothrow_eq<Built, string_view>);
static_assert(std::is_same_v<decltype(std::declval<const Built&>() <=> std::declval<const string_slice&>()), std::strong_ordering>);

namespace {
    // Every pair both ways as real expressions: compiled under the tests'
    // warning flags, nothing reversed is ambiguous
    bool pairs(const string& s, const string_slice& l, const Viewed& n, const Built& m, const Kept& o, const Named& d, const Contract& c,
               string_view v, const std::string& ss, const char* p, const char (&a)[4]) {
        bool r = true;
        r &= (s == s) && (l == l) && (n == n) && (m == m) && (o == o) && (d == d);
        r &= (s == l) && (l == s) && (s == n) && (n == s) && (s == m) && (m == s) && (s == o) && (o == s) && (s == d) && (d == s) && (s == c) && (c == s);
        r &= (l == n) && (n == l) && (l == m) && (m == l) && (n == m) && (m == n) && (n == o) && (o == n) && (d == n) && (n == d) && (c == n) && (n == c) && (l == c) && (c == l);
        r &= (s == v) && (v == s) && (l == v) && (v == l) && (n == v) && (v == n) && (m == v) && (v == m) && (d == v) && (v == d);
        r &= (s == a) && (a == s) && (l == a) && (n == a) && (a == n) && (m == a) && (d == a);
        r &= (s == p) && (p == s) && (n == p) && (m == p) && (l == p);
        r &= (s == ss) && (ss == s) && (l == ss) && (n == ss) && (ss == n) && (m == ss) && (d == ss);
        r &= !(s != l) && !(n != s) && !(s != a) && !(ss != n) && !(c != s);
        r &= !(s < l) && !(l < s) && !(s < n) && !(n < s) && !(n < n) && !(n < m) && !(m < n) && !(s < v) && !(v < s) && !(n < a) && !(s < ss) && !(ss < s) && !(d < s) && !(s < d);
        r &= ((s <=> l) == 0) && ((n <=> s) == 0) && ((n <=> n) == 0) && ((m <=> v) == 0) && ((d <=> d) == 0) && ((s <=> c) == 0);
        return r;
    }
}

TEST(FamiliesDataOperators_Tests, EveryPairBothWays) {
    string s = "abc";
    Viewed n{{}, "abc"};
    Built m{{}, "abc"};
    Kept o{{}, s.as_slice()};
    Named d{{}, "abc", 1};
    Contract c{s.as_slice()};
    char a[4] = "abc";
    EXPECT_TRUE(pairs(s, s.as_slice(), n, m, o, d, c, "abc", std::string("abc"), "abc", a));
    EXPECT_FALSE((s == Viewed{{}, "abd"}));
    EXPECT_TRUE((s < Viewed{{}, "abd"}));
    EXPECT_TRUE((Built{{}, "abd"} > s));
    EXPECT_TRUE((string("\xC3\xA9") > Viewed{{}, "a"}));   // char_traits' order: unsigned bytes
    EXPECT_TRUE((Viewed{{}, "\xC3\xA9"} > s));
    EXPECT_EQ((Viewed{{}, "a"} <=> Viewed{{}, "b"}), std::strong_ordering::less);
    EXPECT_EQ((s <=> Kept{{}, s.as_slice(1)}), std::strong_ordering::less);
}

TEST(FamiliesDataOperators_Tests, AThrowingAsStringReachesTheCaller) {
    string s = "abc";
    Failing f;
    EXPECT_THROW((void)(s == f), std::runtime_error);
    EXPECT_THROW((void)(f == s), std::runtime_error);
    EXPECT_THROW((void)(s.as_slice() == f), std::runtime_error);
    EXPECT_THROW((void)(f < s), std::runtime_error);
    EXPECT_THROW((void)(Viewed{} == f), std::runtime_error);
    EXPECT_THROW((void)(f == f), std::runtime_error);
}

TEST(FamiliesDataOperators_Tests, TheClassesOwnOperatorRuns) {
    // string's own ==: two strings of different objects with equal
    // characters are equal, with the hash of one computed (the shortcut
    // compares hashes before the characters) and without
    string a = "same characters", b = "same characters";
    EXPECT_NE(a.object(), b.object());
    EXPECT_TRUE(a == b);
    (void)a.hash();
    EXPECT_TRUE(a == b);
    (void)b.hash();
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == string("other"));
    // a text slice: the provider's, by the characters (a character slice derives no mixin::comparable, DESIGN 755)
    string_slice x = a.as_slice(0, 4), y = b.as_slice(0, 4);
    EXPECT_TRUE(x == y);
    EXPECT_FALSE(x == a.as_slice(0, 5));
    // a defaulted == beside the provider compares the fields, not the text alone
    Named d1{{}, "abc", 1}, d2{{}, "abc", 2};
    EXPECT_FALSE(d1 == d2);
    EXPECT_TRUE((d1 == Named{{}, "abc", 1}));
    EXPECT_TRUE(d1 == string("abc"));   // the provider's, by the text
    EXPECT_TRUE(d2 == string("abc"));
    EXPECT_TRUE(string("abc") == d2);
    // a text built per call compares by what it builds
    Built m{{}, "abc"};
    EXPECT_TRUE(m == m);
    EXPECT_TRUE((m == Built{{}, "abc"}));
    EXPECT_FALSE((m == Built{{}, "abd"}));
}
