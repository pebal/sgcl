//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// string's constructor from a std::string_view is explicit (DESIGN 985), as
// std::string's is: the copy of a view's characters is spelled at the call,
// string(sv). At compile time, both ways: every form that took a view without
// the constructor compiles unchanged (the assignment, the comparisons, +, the
// searches, the transparent lookups, a set's insert), the forms that went
// through it do not (a copy-initialisation, a const string& parameter, a
// push_back, a map's operator[], an optional), and a conditional between a
// string and a view is a view. And a null pointer constant is no text:
// nullptr and a literal 0 reached a view through const char* in every reader
// of a string and of a text slice and were read as a null C string; each is
// refused at compile time now, as the constructor and + refuse them. The
// expected texts are the operands' characters, by hand.
#include <tests/types.h>
#include <sgcl/txt/format.h>

#include <concepts>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

using namespace sgcl;

namespace {
    // ------------------------------------------------ the constructor itself
    static_assert(!std::is_convertible_v<std::string_view, string>);
    static_assert(std::is_constructible_v<string, std::string_view>);
    static_assert(!std::is_convertible_v<std::u16string_view, u16string> && std::is_constructible_v<u16string, std::u16string_view>);
    // the other ways a string is made stay as they were
    static_assert(std::is_convertible_v<string_slice, string>);
    static_assert(std::is_convertible_v<std::string, string>);
    static_assert(std::is_convertible_v<const char (&)[4], string>);
    static_assert(std::is_convertible_v<const char*, string> && std::is_convertible_v<char*, string>);
    static_assert(!std::is_constructible_v<string, std::nullptr_t>);

    // ------------------------------------------------ what did not take the constructor: unchanged
    template<class V>
    concept AssignsFrom = requires(string& s, const V& v) { { s = v } -> std::same_as<string&>; };
    template<class V>
    concept ComparesWith = requires(const string& s, const string_slice& t, const V& v) {
        { s == v } -> std::same_as<bool>; { v == s } -> std::same_as<bool>; { s != v } -> std::same_as<bool>;
        { s <=> v } -> std::same_as<std::strong_ordering>; { v <=> s } -> std::same_as<std::strong_ordering>;
        { s < v } -> std::same_as<bool>; { v < s } -> std::same_as<bool>; { s.compare(v) } -> std::same_as<int>;
        { t == v } -> std::same_as<bool>; { t <=> v } -> std::same_as<std::strong_ordering>; { t.compare(v) } -> std::same_as<int>;
    };
    template<class V>
    concept AddsBoth = requires(const string& s, const V& v) { { s + v } -> std::same_as<string>; { v + s } -> std::same_as<string>; };
    template<class V>
    concept SplitsBy = requires(const string& s, const V& v) { s.split(v); };
    template<class V>
    concept Searches = requires(const string& s, const string_slice& t, const V& v) {
        s.find(v); s.rfind(v); s.starts_with(v); s.ends_with(v); s.contains(v); s.equal_fold(v);
        t.find(v); t.starts_with(v); t.ends_with(v); t.contains(v);
        s.trim_prefix(v); s.trim_suffix(v); s.replace(v, v); string::concat(s, v);
    };
    template<class V>
    concept LooksUp = requires(const map<string, int>& m, const set<string>& st, const sorted_map<string, int>& sm, const V& v) {
        m.find(v); m.contains(v); m.count(v); st.find(v); st.contains(v); sm.find(v); sm.contains(v);
        std::hash<string>()(v);
    };
    template<class V>
    concept SetInserts = requires(set<string>& st, const V& v) { st.insert(v); };
    template<class V>
    concept Emplaces = requires(vector<string>& parts, map<string, int>& m, const V& v) { parts.emplace_back(v); m.emplace(v, 1); };

    static_assert(AssignsFrom<std::string_view> && AssignsFrom<string_slice> && AssignsFrom<std::string> && AssignsFrom<const char*>);
    static_assert(ComparesWith<std::string_view>);
    static_assert(AddsBoth<std::string_view>);
    static_assert(Searches<std::string_view>);
    // split keeps its separator: kept text, const string& (DESIGN 1025), a view only as string(sv)
    static_assert(!SplitsBy<std::string_view> && SplitsBy<string> && SplitsBy<std::string> && SplitsBy<const char*>);
    static_assert(LooksUp<std::string_view>);
    static_assert(SetInserts<std::string_view>);   // the set makes the key itself: a copy of the view
    static_assert(Emplaces<std::string_view>);
    static_assert(requires(std::string_view v) { { txt::format("{}", v) } -> std::same_as<string>; });

    // ------------------------------------------------ what went through the constructor: stopped
    // (a `return v;` from a function returning string is the
    // copy-initialisation is_convertible asks about)
    template<class V>
    concept PassesToKeptText = requires(void (*kept)(const string&), const V& v) { kept(v); };
    template<class V>
    concept PushesBack = requires(vector<string>& parts, const V& v) { parts.push_back(v); };
    template<class V>
    concept Indexes = requires(map<string, int>& m, const V& v) { m[v]; };
    template<class V>
    concept TriesEmplace = requires(map<string, int>& m, const V& v) { m.try_emplace(v, 1); };
    template<class V>
    concept InsertsOrAssigns = requires(map<string, int>& m, const V& v) { m.insert_or_assign(v, 1); };

    static_assert(!PassesToKeptText<std::string_view> && PassesToKeptText<string> && PassesToKeptText<string_slice>);
    static_assert(PassesToKeptText<std::string> && PassesToKeptText<const char*>);
    static_assert(!PushesBack<std::string_view> && PushesBack<string>);
    static_assert(!Indexes<std::string_view> && Indexes<string> && Indexes<const char*>);
    static_assert(!TriesEmplace<std::string_view> && !InsertsOrAssigns<std::string_view>);
    // a tree's insert takes its element type, as std::set's does: a view is
    // spelled, string(v), and a range of views is still emplaced
    template<class V>
    concept TreeInserts = requires(sorted_set<string>& t, const V& v) { t.insert(v); };
    static_assert(!TreeInserts<std::string_view> && TreeInserts<string> && TreeInserts<const char*>);
    static_assert(requires(sorted_set<string>& t, std::string_view v, vector<std::string_view>& views) {
        t.insert(string(v)); t.emplace(v); t.insert(views.begin(), views.end());
    });
    static_assert(!std::is_convertible_v<std::string_view, std::optional<string>>);
    static_assert(std::is_convertible_v<string, std::optional<string>>);
    // the copy spelled reaches each of them
    static_assert(requires(void (*kept)(const string&), vector<string>& parts, map<string, int>& m, std::string_view v) {
        kept(string(v)); parts.push_back(string(v)); m[string(v)]; m.try_emplace(string(v), 1); std::optional<string>(string(v));
    });

    // a string or a view, chosen at run time: a view (a string converts to a
    // view, a view to a string only explicitly); ambiguous before
    static_assert(std::is_same_v<decltype(true ? std::declval<string&>() : std::declval<std::string_view&>()), std::string_view>);
    static_assert(std::is_same_v<decltype(true ? std::declval<std::string_view&>() : std::declval<const string&>()), std::string_view>);

    // ------------------------------------------------ a null pointer constant is no text
    // Each requirement dependent on T, so that a refusal is an answer, not an
    // error; S a string (or u32string), T a text slice of its characters
    template<class S> concept ComparesNull = requires(S s) { s == nullptr; } || requires(S s) { nullptr == s; }
                                          || requires(S s) { s != nullptr; } || requires(S s) { s < nullptr; }
                                          || requires(S s) { s <=> nullptr; };
    template<class S> concept ComparesZero = requires(S s) { s == 0; } || requires(S s) { 0 == s; } || requires(S s) { s != 0; }
                                          || requires(S s) { s < 0; } || requires(S s) { s <=> 0; };
    template<class S> concept FindsNull = requires(S s) { s.find(nullptr); } || requires(S s) { s.find(nullptr, 0); }
                                       || requires(S s) { s.rfind(nullptr); } || requires(S s) { s.starts_with(nullptr); }
                                       || requires(S s) { s.ends_with(nullptr); } || requires(S s) { s.contains(nullptr); };
    template<class S> concept FindsZero = requires(S s) { s.find(0); } || requires(S s) { s.rfind(0); }
                                       || requires(S s) { s.starts_with(0); } || requires(S s) { s.ends_with(0); }
                                       || requires(S s) { s.contains(0); };
    template<class S> concept SetsNull = requires(S s) { s.find_first_of(nullptr); } || requires(S s) { s.find_last_of(nullptr); }
                                      || requires(S s) { s.find_first_not_of(nullptr); } || requires(S s) { s.find_last_not_of(nullptr); };
    template<class S> concept ComparesNullAsText = requires(S s) { s.compare(nullptr); } || requires(S s) { s.compare(0); }
                                                || requires(S s) { s.compare(0, 1, nullptr); } || requires(S s) { s.compare(0, 1, 0); }
                                                || requires(S s) { s.compare(0, 1, nullptr, 0, 1); }
                                                || requires(S s) { s.equal_fold(nullptr); } || requires(S s) { s.equal_fold(0); };
    template<class S> concept TrimsNull = requires(S s) { s.trim(nullptr); } || requires(S s) { s.trim_left(nullptr); }
                                       || requires(S s) { s.trim_right(nullptr); } || requires(S s) { s.trim_prefix(nullptr); }
                                       || requires(S s) { s.trim_suffix(nullptr); } || requires(S s) { s.trim_prefix(0); }
                                       || requires(S s) { s.trim_suffix(0); } || requires(S s) { s.trim(0); };
    template<class S> concept SplitsNull = requires(S s) { s.split(nullptr); } || requires(S s) { s.split(nullptr, 2); }
                                        || requires(S s) { s.split(0); };
    template<class S> concept ReplacesNull = requires(S s) { s.replace(nullptr, "b"); } || requires(S s) { s.replace("a", nullptr); }
                                          || requires(S s) { s.replace(0, "b"); } || requires(S s) { s.replace("a", 0); }
                                          || requires(S s, std::string_view v) { s.replace(v, nullptr); }
                                          || requires(S s, std::string_view v) { s.replace(nullptr, v); }
                                          || requires(S s, std::string_view v) { s.replace(v, 0); }
                                          || requires(S s) { s.replace(nullptr, nullptr); } || requires(S s) { s.replace(0, 0); };
    template<class S> concept MakesOfNull = requires(S s) { S::concat(s, nullptr); } || requires { S::concat(nullptr); }
                                         || requires(S s) { S::concat(s, 0); }
                                         || requires(vector<S> parts) { S::join(parts, nullptr); }
                                         || requires(vector<S> parts) { S::join(parts, 0); };
    template<class S> concept HashesNull = requires { std::hash<S>()(nullptr); } || requires { std::hash<S>()(0); };
    template<class S> concept HashesNullOf = requires { S::hash_of(nullptr); } || requires { S::hash_of(0); };
    // NULL, an integer constant of a pointer's width here, is refused as 0 is
    template<class S> concept TakesNULL = requires(S s) { s.compare(NULL); } || requires(S s) { s.equal_fold(NULL); }
                                       || requires(S s) { s.trim_prefix(NULL); } || requires(S s) { s.trim_suffix(NULL); }
                                       || requires(S s) { s.replace(NULL, "b"); } || requires(S s) { s.replace("a", NULL); }
                                       || requires { S::hash_of(NULL); } || requires(S s) { s == NULL; } || requires(S s) { s.find(NULL); };

    static_assert(!ComparesNull<string> && !ComparesZero<string>);
    static_assert(!ComparesNull<string_slice> && !ComparesZero<string_slice>);
    static_assert(!FindsNull<string> && !FindsZero<string> && !FindsNull<string_slice> && !FindsZero<string_slice>);
    static_assert(!SetsNull<string> && !SetsNull<string_slice> && !SetsNull<u32string> && !SetsNull<slice<const char32_t>>);
    static_assert(!ComparesNullAsText<string> && !ComparesNullAsText<string_slice>);
    static_assert(!TrimsNull<string> && !TrimsNull<string_slice> && !TrimsNull<u32string> && !TrimsNull<slice<const char32_t>>);
    static_assert(!SplitsNull<string>);
    static_assert(!ReplacesNull<string>);
    static_assert(!MakesOfNull<string>);
    static_assert(!HashesNull<string> && !HashesNull<string_slice> && !HashesNullOf<string>);
    static_assert(!FindsNull<u32string> && !ComparesNull<u32string> && !ComparesNullAsText<u32string>);
    static_assert(!TakesNULL<string>);

    // the same forms with a text compile: the refusals are of the null
    // pointer alone
    template<class S> concept ReadsText = requires(S s, const char* p, std::string_view v) {
        s == p; s == v; s < v; s <=> v; s.find(p); s.find(v, 0); s.rfind(v); s.starts_with(p); s.ends_with(v); s.contains(v);
        s.find(v.data(), 0, 0); s.find_first_of(v); s.find_last_not_of(p); s.compare(v); s.compare(0, 1, v); s.compare(0, 1, v, 0, 1);
        s.equal_fold(p); s.trim(v); s.trim_left(p); s.trim_right(v); s.trim_prefix(v); s.trim_suffix(p);
        s.find('a'); s.contains('a'); s.find(U'ż');
    };
    template<class S> concept MakesText = requires(S s, const char* p, std::string_view v, vector<S> parts) {
        s.split(S(v)); s.split(p); s.split(','); s.replace(v, p); s.replace("a", "b"); s.replace('a', 'b'); S::concat(s, v, p, 'x');
        S::join(parts, v); S::join(parts, p); S::join(parts, ','); std::hash<S>()(v); std::hash<S>()(p); S::hash_of(v); S::hash_of("a");
    };
    static_assert(ReadsText<string> && ReadsText<string_slice> && MakesText<string>);
    // and {}, the empty view where it was one, still is: the deleted forms
    // deduce their argument, {} deduces nothing
    template<class S> concept TakesEmptyBraces = requires(S s) {
        s.compare({}); s.compare(0, 0, {}); s.equal_fold({}); s.trim_prefix({}); s.trim_suffix({}); S::hash_of({});
        s.replace({}, "b"); s.replace("a", {});
    };
    static_assert(TakesEmptyBraces<string>);
    static_assert(requires(string_slice t) { t.trim_prefix({}); t.trim_suffix({}); t.compare({}); });
}

// The copy of a view is spelled and is a copy: a new object of the view's
// characters, whatever the view points at; the assignment from a view and a
// set's insert of one copy the same way, with nothing spelled
TEST(StringExplicit_Tests, AViewIsCopiedWhereTheCallSaysSo) {
    const string kept("hello, world");
    const std::string_view of_kept = kept.as_string_view();
    const string copy(of_kept);
    EXPECT_EQ(copy, "hello, world");
    EXPECT_NE(copy.object(), kept.object());   // a view has no owner to share
    string assigned;
    assigned = of_kept.substr(7);
    EXPECT_EQ(assigned, "world");
    EXPECT_EQ(string(std::string_view()), string());
    EXPECT_EQ(string(std::string_view()).object(), nullptr);   // the empty string allocates nothing
    set<string> names;
    EXPECT_TRUE(names.insert(of_kept.substr(0, 5)).second);
    EXPECT_TRUE(names.contains("hello"));
    EXPECT_FALSE(names.insert(std::string_view("hello")).second);
    EXPECT_EQ(names.size(), 1u);
}

// A conditional between a string and a view is the view: of the string's
// characters on one side, of the view's on the other
TEST(StringExplicit_Tests, AStringOrAViewIsAView) {
    const string s("left");
    const std::string_view v("right");
    for (bool which : {true, false}) {
        auto chosen = which ? s : v;
        static_assert(std::is_same_v<decltype(chosen), std::string_view>);
        EXPECT_EQ(chosen, which ? "left" : "right");
        EXPECT_EQ(chosen.data(), which ? s.data() : v.data());   // no copy on either side
    }
}

// What reads a text reads a view as it reads a string: the comparisons both
// ways, +, the searches and a map's lookup by a view, with no string made
TEST(StringExplicit_Tests, TheReadersTakeAViewAsTheyDid) {
    const string s("a/b/c");
    const std::string_view v("a/b/c");
    EXPECT_TRUE(s == v && v == s && !(s != v) && (s <=> v) == 0);
    EXPECT_EQ(s + std::string_view("/d"), "a/b/c/d");
    EXPECT_EQ(std::string_view("z/") + s, "z/a/b/c");
    EXPECT_EQ(s.find(std::string_view("b")), 2u);
    EXPECT_TRUE(s.starts_with(v.substr(0, 2)) && s.ends_with(v.substr(3)) && s.contains(std::string_view("/b/")));
    map<string, int> m;
    m[string(v)] = 7;
    ASSERT_TRUE(m.contains(v));
    EXPECT_EQ(m.find(v)->second, 7);
    EXPECT_EQ(s.replace(std::string_view("/"), std::string_view("-")), "a-b-c");
    EXPECT_EQ(txt::format("[{}]", v.substr(2)), "[b/c]");
}
