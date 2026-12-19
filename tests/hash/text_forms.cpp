//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of hash (DESIGN 962, 965, 980). mixin::hasher's update() and
// of() take a text in one form, string_view, which every text a caller holds
// converts to (a string, a text slice, a std::string, a literal, an array of
// char, a pointer, a std::string_view, a class of the program's with a view);
// an array is read as std's view reads it, to its first NUL. Before 965 the
// set had seven forms for one text argument (const string&, both slices, the
// array, a pointer template, std::string_view, const std::string&). jump,
// and pick and remove of rendezvous and ring, read their key or node and take
// a string_view; add keeps the node's name and keeps const string&. of_file
// reads its path (the file it opens is closed before it returns);
// async_of_file keeps it for its task and keeps const string&.
#include <tests/hash/common.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/consistent.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <tests/common/temp_dir.h>
#include <tests/common/text_kinds.h>

#include <string>
#include <string_view>

namespace {
    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "abc";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("abc"); }
    };

    template<class A>
    concept Hashes = requires(hash::xxh3_64& h, hash::crc32& c, const A& a) {
        h.update(a); c.update(a); hash::xxh3_64::of(a); hash::xxh3_64::of(a, uint64_t(7)); hash::crc32::of(a);
    };

    template<class A>
    concept Picks = requires(hash::rendezvous& r, hash::ring& g, const A& a) {
        hash::jump(a, 10u); r.pick(a); r.pick(a, 2); r.remove(a); g.pick(a); g.pick(a, 2); g.remove(a);
    };

    template<class A>
    concept Adds = requires(hash::rendezvous& r, hash::ring& g, const A& a) { r.add(a); g.add(a); };

    template<class A>
    concept OfFile = requires(const A& a) { hash::crc32::of_file(a); };

    template<class A>
    concept AsyncOfFile = requires(const A& a) { hash::crc32::async_of_file(a); };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value
                             && C<slice<char>>::value && C<Viewed>::value;

    // The texts a const string& takes (a slice of characters the caller may
    // write is no text slice: it reaches a string through two conversions;
    // a view's copy is spelled at the call, string(v), DESIGN 985)
    template<template<class> class C>
    constexpr bool every_kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                                  && !C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class G>
    concept AddsNull = requires(G& g) { g.add(nullptr); };

    template<class A> struct HA { static constexpr bool value = Hashes<A>; };
    template<class A> struct PI { static constexpr bool value = Picks<A>; };
    template<class A> struct AD { static constexpr bool value = Adds<A>; };
    template<class A> struct OF { static constexpr bool value = OfFile<A>; };
    template<class A> struct AO { static constexpr bool value = AsyncOfFile<A>; };
}

// Every text a caller holds reaches update() and of() by one conversion, and
// the bytes forms stay as they were; what has no view, a text built per call,
// passes through its as_string() at the call, and elements of char that are
// no text (a vector<char>) through their bytes
TEST(HashTextForms_Tests, UpdateTakesEveryText) {
    static_assert(every_text<HA>);
    static_assert(Hashes<span<const byte>> && Hashes<span<byte>> && Hashes<vector<byte>> && Hashes<slice<const byte>>);
    static_assert(Hashes<array<byte, 4>>);
    static_assert(!Hashes<Built> && requires(hash::xxh3_64& h, const Built& b) { h.update(b.as_string()); });
    static_assert(!Hashes<vector<char>> && !Hashes<int>);
    EXPECT_EQ(hash::xxh3_64::of(Built().as_string()), hash::xxh3_64::of("abc"));
    EXPECT_EQ(hash::xxh3_64::of(Viewed()), hash::xxh3_64::of("abc"));
}

TEST(HashTextForms_Tests, EveryKindHashesAlike) {
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("the key 17", [](const auto& t) {
        hash::xxh3_64 h;
        h.update(t);
        return h.value();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("the key 17", [](const auto& t) {
        hash::fnv64a h;
        h.update(t);
        h.update(t);
        return h.value();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("the key 17", [](const auto& t) { return hash::crc32::of(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("the key 17", [](const auto& t) { return hash::xxh3_64::of(t, uint64_t(7)); }));
    // an array is read to its first NUL, as std's view reads it (DESIGN 980)
    const char cut[8] = {'a', 'b', '\0', 'x'};
    EXPECT_EQ(hash::xxh3_64::of(cut), hash::xxh3_64::of("ab"));
}

TEST(HashTextForms_Tests, ConsistentHashesReadTheKey) {
    static_assert(every_text<PI> && every_kept_text<AD> && Adds<Built> && !Picks<Built>);
    static_assert(requires(hash::rendezvous& r, hash::ring& g, std::string_view v) { r.add(string(v)); g.add(string(v)); });
    static_assert(!AddsNull<hash::ring> && !AddsNull<hash::rendezvous>);
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("user:1042", [](const auto& k) { return hash::jump(k, 1000u); }));
    hash::rendezvous r;
    hash::ring g;
    for (const char* n : {"a", "b", "c", "d"}) {
        r.add(string(n));
        g.add(string(n));
    }
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("user:1042", [&](const auto& k) { return *r.pick(k); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("user:1042", [&](const auto& k) { return r.pick(k, 3); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("user:1042", [&](const auto& k) { return *g.pick(k); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("user:1042", [&](const auto& k) { return g.pick(k, 3); }));
    // remove by every kind: each takes the node out once
    sgcl_test::each_text_and_view("c", [&](const auto& n) {
        hash::rendezvous a = r.clone();
        hash::ring b = g.clone();
        EXPECT_TRUE(a.remove(n));
        EXPECT_FALSE(a.remove(n));
        EXPECT_TRUE(b.remove(n));
        EXPECT_FALSE(b.remove(n));
        EXPECT_EQ(a.size(), 3u);
        EXPECT_EQ(b.size(), 3u);
        return 0;
    });
}

// of_file takes its path as a view (the file is opened and closed in the
// call), async_of_file as a string (its task keeps the path)
TEST(HashTextForms_Tests, OfFileReadsThePath) {
    static_assert(every_text<OF> && every_kept_text<AO>);
    static_assert(requires(std::string_view v) { hash::crc32::async_of_file(string(v)); });
    static_assert(!OfFile<Built> && AsyncOfFile<Built>);
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "hash-forms-*");
    ASSERT_TRUE(dir);
    string path = io::path::join(*dir, "some.bin");
    ASSERT_TRUE(io::write_file(path, "some bytes"));
    const std::string std_path(path.as_string_view());
    auto a = hash::crc32::of_file(path);
    auto b = hash::crc32::of_file(std_path);
    auto c = hash::crc32::of_file(string_view(std_path));
    auto d = hash::crc32::of_file(std_path.c_str());
    ASSERT_TRUE(a && b && c && d);
    EXPECT_EQ(*a, hash::crc32::of("some bytes"));
    EXPECT_EQ(*b, *a);
    EXPECT_EQ(*c, *a);
    EXPECT_EQ(*d, *a);
    io::remove_all(*dir);
}
