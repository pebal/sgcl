//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text rules of core (DESIGN 642, 825): a slice always holds its owner —
// a std::string, a pointer, a literal and a std::string_view make none,
// slice(nullptr) refused; a string made implicitly of a slice (the whole of a
// string the same object, a piece copied) and of a std::string; substr and the
// trims as slices of the same owner; the lookups of string-keyed containers by
// every text, each with one overload to take it.
#include <tests/types.h>

#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {
    // What a function of the library that reads text or keeps it sees
    size_t read_view(string_view s) {
        return s.size();
    }

    const void* kept_text(const string& s) {
        return s.object();
    }

    template<class T>
    concept FromNull = requires { T(nullptr); };

    template<class S>
    concept HasToOwned = requires (const S& s) { s.to_owned(); } || requires (const S& s) { s.owned(); };

}

// The conversions, both ways where the rules give them
// text without an owner makes no slice, in either form (DESIGN 825)
static_assert(!std::is_constructible_v<string_slice, std::string>);
static_assert(!std::is_constructible_v<string_slice, const std::string&>);
static_assert(!std::is_constructible_v<string_slice, std::string_view>);
static_assert(!std::is_constructible_v<string_slice, const char*>);
static_assert(!std::is_constructible_v<string_slice, char*>);
static_assert(!std::is_constructible_v<string_slice, const char (&)[3]>);
static_assert(!std::is_constructible_v<slice<const wchar_t>, const std::wstring&>);
static_assert(!std::is_constructible_v<slice<const byte>, const std::string&>);
static_assert(!std::is_constructible_v<slice<const byte>, const char*>);
static_assert(std::is_convertible_v<const string&, string_slice>);         // what has an owner
static_assert(std::is_convertible_v<const string&, slice<const byte>>);
static_assert(!std::is_constructible_v<string_slice, const unsigned char*>);
static_assert(!std::is_constructible_v<string_slice, const int*>);
static_assert(!std::is_constructible_v<slice<char>, const std::string&>);   // no writing into a std::string's characters
static_assert(!FromNull<string_slice>);
static_assert(!FromNull<slice<int>>);
static_assert(!FromNull<slice<const byte>>);
static_assert(!std::is_constructible_v<string_slice, int>);                  // 0 is a null
static_assert(std::is_convertible_v<string_slice, string>);
static_assert(std::is_convertible_v<std::string, string>);
static_assert(!std::is_convertible_v<std::string_view, string>);            // a view's copy spelled, string(sv) (DESIGN 985)
static_assert(std::is_constructible_v<string, std::string_view>);
static_assert(!std::is_convertible_v<std::vector<char>, string>);           // a range of characters: from_range, its one form (DESIGN 1021, 1025)
static_assert(!std::is_constructible_v<string, std::vector<char>>);
static_assert(std::is_constructible_v<string, from_range_t, std::vector<char>>);
static_assert(std::is_same_v<decltype(string().substr()), string_slice>);
static_assert(std::is_same_v<decltype(string().trim()), string_slice>);
static_assert(std::is_same_v<decltype(string().trim(" ")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim(std::string_view(" "))), string_slice>);
static_assert(std::is_same_v<decltype(string().trim(U"«")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_left()), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_left("x")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_left(U"«")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_right()), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_right("x")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_right(U"«")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_prefix("x")), string_slice>);
static_assert(std::is_same_v<decltype(string().trim_suffix(std::string_view("x"))), string_slice>);
static_assert(std::is_same_v<decltype(u16string().trim()), slice<const char16_t>>);
static_assert(!HasToOwned<string_slice> && !HasToOwned<slice<const byte>> && !HasToOwned<slice<int>>);   // a slice always has its owner: nothing to own

TEST(TextRules_Tests, TextWithoutAnOwnerIsReadAsAViewOrCopied) {
    std::string text("key=value");
    EXPECT_EQ(read_view(text), 9u);           // read: a string_view
    string kept = text;                        // kept: copied into a string, which owns it
    string_slice s = kept;
    EXPECT_EQ(s.owner().get(), kept.object());
    EXPECT_NE(static_cast<const void*>(s.data()), static_cast<const void*>(text.data()));
    EXPECT_EQ(s, "key=value");

    std::string with_nul("a\0b", 3);          // every character, the NUL inside too
    string n = with_nul;
    EXPECT_EQ(n.size(), 3u);
    EXPECT_EQ(read_view("pointer"), 7u);
    const char* none = nullptr;                // a null pointer is the empty text
    EXPECT_TRUE(string(none).empty());
    EXPECT_EQ(read_view(""), 0u);
    char brim[3] = {'x', 'y', 'z'};            // an array is the array's: to its end, never past it
    EXPECT_EQ(string(brim).size(), 3u);
    char buffer[8] = {'a', 'b', 0, 'c', 'd', 'e', 'f', 0};
    EXPECT_EQ(string(buffer).size(), 2u);      // ... or to its first NUL

    slice<const byte> bytes = kept;            // the bytes of the copy, with its owner
    EXPECT_EQ(bytes.owner().get(), kept.object());
    EXPECT_EQ(bytes.size(), 9u);

    string_slice empty = string(std::string());
    EXPECT_TRUE(empty.empty());
    EXPECT_FALSE(empty.owner());               // the empty slice: the one without an owner
}

TEST(TextRules_Tests, AWholeStringSliceIsTheSameObject) {
    string source("the whole text");
    string_slice whole = source;
    string same = whole;                       // implicit, no copy
    EXPECT_EQ(same.object(), source.object());
    EXPECT_EQ(kept_text(whole), source.object());

    string_slice piece = source.as_slice(4, 5);
    string copied = piece;                     // a piece: a string of its own
    EXPECT_NE(copied.object(), source.object());
    EXPECT_EQ(copied, "whole");

    std::string outside("not managed");
    string from_outside = outside;             // a std::string: copied into a string of its own
    EXPECT_NE(from_outside.object(), nullptr);
    EXPECT_EQ(from_outside, "not managed");

    vector<char> chars = {'a', 'b'};           // the whole of a vector's buffer is no string's object
    string from_vector = string_slice(chars);
    EXPECT_NE(from_vector.object(), static_cast<const void*>(chars.data()));
    EXPECT_EQ(from_vector, "ab");

    string from_empty = string_slice();
    EXPECT_TRUE(from_empty.empty());
    EXPECT_EQ(from_empty.object(), nullptr);

    string moved_from = source;                // a move copies the word: the source keeps its value
    string moved = std::move(moved_from);
    string again = moved_from.as_slice();
    EXPECT_EQ(again.object(), source.object());
}

TEST(TextRules_Tests, AStringOfAStdStringCopies) {
    std::string text("from std");
    string s = text;
    EXPECT_EQ(s, "from std");
    EXPECT_NE(static_cast<const void*>(s.data()), static_cast<const void*>(text.data()));
    string e = std::string();
    EXPECT_TRUE(e.empty());
    string n = std::string("a\0b", 3);
    EXPECT_EQ(n.size(), 3u);
    EXPECT_NE(kept_text(text), nullptr);
    s = std::string("assigned");
    EXPECT_EQ(s, "assigned");
    wstring w = std::wstring(L"wide");
    EXPECT_EQ(w.size(), 4u);
}

TEST(TextRules_Tests, SubstrIsASliceOfTheSameObject) {
    string s("hello, world");
    string_slice world = s.substr(7);
    EXPECT_EQ(world, "world");
    EXPECT_EQ(world.owner().get(), s.object());
    EXPECT_EQ(world.data(), s.data() + 7);
    EXPECT_EQ(s.substr(0, 5), "hello");
    EXPECT_EQ(s.substr(7, 100), "world");                  // n cut to the size
    EXPECT_EQ(string(s.substr()).object(), s.object());     // the whole: the same object again
    EXPECT_EQ(string(s.substr(0, string::npos)).object(), s.object());
    EXPECT_TRUE(s.substr(s.size()).empty());
    EXPECT_FALSE(s.substr(s.size()).owner());               // an empty piece keeps nothing alive
    EXPECT_FALSE(s.substr(3, 0).owner());
    EXPECT_EQ(s.substr(11, 1), "d");                        // one character
    EXPECT_THROW(s.substr(s.size() + 1), out_of_range);
    EXPECT_THROW(s.substr(string::npos), out_of_range);

    string empty;
    EXPECT_TRUE(empty.substr().empty());
    EXPECT_TRUE(empty.substr(0, 5).empty());
    EXPECT_THROW(empty.substr(1), out_of_range);
}

TEST(TextRules_Tests, TheTrimsAreSlicesOfTheSameObject) {
    string padded(" \t hello \n");
    auto in = [&](const string_slice& r) {
        return r.owner().get() == padded.object() && r.data() >= padded.data() && r.data() + r.size() <= padded.data() + padded.size();
    };
    EXPECT_EQ(padded.trim(), "hello");
    EXPECT_TRUE(in(padded.trim()));
    EXPECT_EQ(padded.trim_left(), "hello \n");
    EXPECT_TRUE(in(padded.trim_left()));
    EXPECT_EQ(padded.trim_right(), " \t hello");
    EXPECT_TRUE(in(padded.trim_right()));

    string xs("xxhixx");
    EXPECT_EQ(xs.trim("x"), "hi");
    EXPECT_EQ(xs.trim(std::string_view("x")), "hi");
    EXPECT_EQ(xs.trim_left("x"), "hixx");
    EXPECT_EQ(xs.trim_right(std::string_view("x")), "xxhi");
    EXPECT_EQ(xs.trim_left("x").owner().get(), xs.object());

    string quoted("«Łódź»");
    EXPECT_EQ(quoted.trim(U"«»"), "Łódź");
    EXPECT_EQ(quoted.trim_left(U"«»"), "Łódź»");
    EXPECT_EQ(quoted.trim_right(U"«»"), "«Łódź");
    EXPECT_EQ(quoted.trim(U"«»").owner().get(), quoted.object());

    string kv("key=value");
    EXPECT_EQ(kv.trim_prefix("key="), "value");
    EXPECT_EQ(kv.trim_suffix(std::string_view("=value")), "key");
    EXPECT_EQ(kv.trim_prefix("key=").data(), kv.data() + 4);
    EXPECT_EQ(kv.trim_prefix(kv), "");                       // itself as the argument: all of it
    EXPECT_FALSE(kv.trim_prefix(kv).owner());

    // nothing to trim: the whole string, which makes that object again
    string plain("plain");
    EXPECT_EQ(string(plain.trim()).object(), plain.object());
    EXPECT_EQ(string(plain.trim_left()).object(), plain.object());
    EXPECT_EQ(string(plain.trim_right()).object(), plain.object());
    EXPECT_EQ(string(plain.trim("x")).object(), plain.object());
    EXPECT_EQ(string(plain.trim(U"«")).object(), plain.object());
    EXPECT_EQ(string(plain.trim_prefix("x")).object(), plain.object());
    EXPECT_EQ(string(plain.trim_suffix("x")).object(), plain.object());

    // all of it trimmed: empty, without an owner
    string blank(" \t\n");
    EXPECT_TRUE(blank.trim().empty() && blank.trim_left().empty() && blank.trim_right().empty());
    EXPECT_FALSE(blank.trim().owner() || blank.trim_left().owner() || blank.trim_right().owner());
    EXPECT_FALSE(xs.trim("xhi").owner());
    EXPECT_FALSE(quoted.trim(U"«»Łódź").owner());

    // the empty string, and one character
    string empty;
    EXPECT_TRUE(empty.trim().empty() && empty.trim("x").empty() && empty.trim(U"x").empty()
                && empty.trim_left().empty() && empty.trim_right().empty()
                && empty.trim_prefix("").empty() && empty.trim_suffix("x").empty());
    string one("a");
    EXPECT_EQ(one.trim(), "a");
    EXPECT_EQ(string(one.trim_prefix("")).object(), one.object());   // an empty prefix is there: nothing removed
    EXPECT_TRUE(one.trim_suffix("a").empty());

    u16string wide(u"  w  ");
    EXPECT_EQ(wide.trim(), u"w");
    EXPECT_EQ(wide.trim().owner().get(), wide.object());
}

TEST(TextRules_Tests, APieceKeepsItsStringAlive) {
    settle_heap();
    string_slice kept;
    off_frame([&] {
        string line("   a long line of text   ");
        kept = line.trim();
    });
    settle_heap();
    off_frame([&] {
        EXPECT_EQ(kept, "a long line of text");
        EXPECT_TRUE(kept.owner());
        kept = string_slice();
    });
}

TEST(TextRules_Tests, TheLookupsTakeEveryText) {
    string alice("alice"), bob("bob");
    string line("name=alice;");
    string_slice name = line.as_slice(5, 5);
    std::string std_name("alice");
    std::string_view view("bob");
    const char* pointer = "alice";

    set<string> names = {alice, bob};
    EXPECT_TRUE(names.contains(name));
    EXPECT_TRUE(names.contains(std_name));
    EXPECT_TRUE(names.contains(view));
    EXPECT_TRUE(names.contains(pointer));
    EXPECT_TRUE(names.contains("bob"));
    EXPECT_FALSE(names.contains(line.as_slice(0, 4)));
    EXPECT_FALSE(names.contains(std::string("carol")));

    map<string, int> ages = {{alice, 30}, {bob, 40}};
    ASSERT_NE(ages.find(name), ages.end());
    EXPECT_EQ(ages.find(name)->second, 30);
    EXPECT_EQ(ages.find(std_name)->second, 30);
    EXPECT_EQ(ages.count(view), 1u);
    EXPECT_EQ(ages.find(line.as_slice(0, 4)), ages.end());

    sorted_map<string, int> sorted = {{alice, 1}, {bob, 2}};
    EXPECT_EQ(sorted.find(name)->second, 1);
    EXPECT_TRUE(sorted.contains(std_name));
    sorted_set<string> sorted_names = {alice};
    EXPECT_TRUE(sorted_names.contains(name));
    flat_map<string, int> flat = {{alice, 1}};
    EXPECT_TRUE(flat.contains(name));
    EXPECT_TRUE(flat.contains(std_name));

    set<string_slice> slices = {name};
    EXPECT_TRUE(slices.contains(alice));
    EXPECT_TRUE(slices.contains(std_name));
    EXPECT_TRUE(slices.contains("alice"));

    // one hash for every text of the same characters, the string's kept one
    std::hash<string> h;
    EXPECT_EQ(h(name), alice.hash());
    EXPECT_EQ(h(std_name), alice.hash());
    EXPECT_EQ(h(pointer), alice.hash());
    EXPECT_EQ(h("alice"), alice.hash());
    EXPECT_EQ(h(alice), alice.hash());
    std::hash<string_slice> hs;
    EXPECT_EQ(hs(name), alice.hash());
    EXPECT_EQ(hs(std_name), alice.hash());
    EXPECT_EQ(hs(alice), alice.hash());
    char brim[5] = {'a', 'l', 'i', 'c', 'e'};   // an array to its end
    EXPECT_EQ(h(brim), alice.hash());
}

TEST(TextRules_Tests, OneOverloadTakesEveryTextOfTheSeparator) {
    string csv("a, b, c");
    std::string sep(", ");
    string sep_string(", ");
    auto count = [](const string::pieces& p) {
        size_t n = 0;
        for (string_slice piece : p) {
            n += piece.size();
        }
        return n;
    };
    EXPECT_EQ(count(csv.split(", ")), 3u);
    EXPECT_EQ(count(csv.split(sep)), 3u);
    EXPECT_EQ(count(csv.split(sep_string)), 3u);
    EXPECT_EQ(count(csv.split(sep_string.as_slice())), 3u);
    EXPECT_EQ(count(csv.split(string(std::string_view(sep)))), 3u);
    EXPECT_EQ(count(csv.split(sep.c_str())), 3u);
    EXPECT_EQ(count(csv.split(',')), 5u);

    // a separator past the inline room: a string's own object kept, a piece copied
    string long_sep("::::::::::::::::::::");   // 20
    string joined = string::concat("x", long_sep, "y");
    auto pieces = joined.split(long_sep);
    EXPECT_EQ(pieces.text().object(), joined.object());
    std::vector<std::string> parts;
    for (string_slice p : joined.split(joined.as_slice(1, 20))) {
        parts.push_back(p.str());
    }
    EXPECT_EQ(parts, (std::vector<std::string>{"x", "y"}));
}

TEST(TextRules_Tests, TheComparisonsTakeEveryText) {
    string s("abc");
    string_slice sl = s;
    std::string ss("abc");
    std::string_view sv("abc");
    EXPECT_TRUE(s == sl && sl == s && s == ss && ss == s && sl == ss && ss == sl && s == sv && sl == sv);
    EXPECT_TRUE(s == "abc" && sl == "abc" && s == ss.c_str() && sl == ss.c_str());
    std::string bigger("abd");
    EXPECT_TRUE(s < bigger && sl < bigger && bigger > s && bigger > sl);
    EXPECT_EQ(s + sl, "abcabc");
    EXPECT_EQ(sl + s, "abcabc");
    EXPECT_EQ(s + ss, "abcabc");
    EXPECT_EQ(ss + s, "abcabc");
}
