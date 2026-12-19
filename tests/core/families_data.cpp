//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// core: the data families (DESIGN 744, RULES section 4 "Shared interfaces",
// MIXINS.md §5, §9): family::text (as_string() | as_slice(); implies
// bytes), family::bytes (as_span()), family::elements<T> (as_slice()).
// Every member asserted, the negations (string_view, the std texts, a
// look-alike with the methods and no line, a line without the contract),
// every operation of each family through `const req::declares<F> auto&` on
// every member and on minimal classes of the test's own that give only the
// contract (one with as_string() alone, one with as_slice() alone, one with
// as_string_view() beside), the provider's derived forms and their costs (a
// slice of a string shares its object), slice<const T> from each member, the
// keep forms of core with every form of argument, the boundaries of every
// new or changed method, req::handle on string (atomic<string>).
#include <tests/types.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/float16.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/core/mapper.h>

#include <array>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace sgcl;

namespace {
    // The minimal classes of the family: the line and one form of the
    // contract, nothing else (no provider)
    struct MinString {
        using families = sgcl::families<family::text>;
        std::string text;
        string as_string() const { return string(text); }
    };

    struct MinSlice {
        using families = sgcl::families<family::text>;
        string_slice piece;
        string_slice as_slice() const noexcept { return piece; }
    };

    struct MinViewString {   // as_string_view() beside as_string()
        using families = sgcl::families<family::text>;
        std::string text;
        string as_string() const { return string(text); }
        string_view as_string_view() const noexcept { return text; }
    };

    // The same three with the provider: what a class of the program derives
    // for the read side; one form each, the provider derives the other
    struct Built : mixin::text<Built> {   // as_string() alone: text built on each call
        using families = sgcl::families<family::text>;
        int n = 0;
        string as_string() const { return to_string(n); }
    };

    struct Kept : mixin::text<Kept> {   // as_slice() alone: a piece of a string the object keeps
        using families = sgcl::families<family::text>;
        string_slice piece;
        string_slice as_slice() const noexcept { return piece; }
    };

    struct Viewed : mixin::text<Viewed> {   // as_string_view() alone: characters in memory of its own
        using families = sgcl::families<family::text>;
        char chars[16] = "abc";
        string_view as_string_view() const noexcept { return chars; }
    };

    // bytes: as_span() alone (copied into a slice), and with as_slice()
    struct MinBytes {
        using families = sgcl::families<family::bytes>;
        byte data[4] = {byte{1}, byte{2}, byte{3}, byte{4}};
        span<const byte> as_span() const noexcept { return data; }
    };

    struct OwnedBytes {
        using families = sgcl::families<family::bytes>;
        vector<byte> data;
        span<const byte> as_span() const noexcept { return span<const byte>(data.as_slice().data(), data.size()); }
        slice<const byte> as_slice() const noexcept { return data.as_slice(); }
    };

    // elements<int>: as_slice() alone
    struct MinElements {
        using families = sgcl::families<family::elements<int>>;
        vector<int> values;
        slice<const int> as_slice() const noexcept { return values.as_slice(); }
    };

    // Classes of the program derived from members: the as_slice() a base of
    // the program declares is the class's own (no copy), the one mixin::text
    // derives for the base is still the provider's (DESIGN 889)
    struct DerivedElements : MinElements {};
    struct DerivedKept : Kept {};
    struct DerivedViewed : Viewed {};

    // The right methods and no line: not a member (nominal); a line without
    // the contract: not a member either
    struct LookAlike {
        string as_string() const { return "x"; }
        string_slice as_slice() const noexcept { return {}; }
        span<const byte> as_span() const noexcept { return {}; }
        string_view as_string_view() const noexcept { return "x"; }
    };

    struct ListedWithoutContract {
        using families = sgcl::families<family::text, family::bytes, family::elements<int>>;
    };

    // A type the program cannot change, joined through family_traits
    struct VendorText {
        std::string value;
        string as_string() const { return string(value); }
    };

    // A text built per call whose as_string() throws: what the keep forms
    // propagate (deny is noexcept only where the member's form read is)
    struct Failing : mixin::text<Failing> {
        using families = sgcl::families<family::text>;
        string as_string() const { throw std::runtime_error("no text"); }
    };

    // An own as_string() that is noexcept: the keep forms are too
    struct Steady : mixin::text<Steady> {
        using families = sgcl::families<family::text>;
        string text;
        string as_string() const noexcept { return text; }
    };

    // A type that declares nothing: the std traits probe the keep forms
    // with it and get false, behind the ListsFamilies guard (DESIGN 744)
    struct Nothing {};

    // Reading any text: the two spellings a library function has (a slice
    // of it, a string of it)
    size_t length_through_slice(const req::declares<family::text> auto& t) {
        return string_slice(t).size();
    }

    string whole(const req::declares<family::text> auto& t) {
        return string(t);
    }

    // Bytes and elements through the form
    size_t bytes_count(const req::declares<family::bytes> auto& b) {
        return b.as_span().size();
    }

    slice<const byte> keep_bytes(const req::declares<family::bytes> auto& b) {
        return slice<const byte>(b);
    }

    template<class T>
    slice<const T> keep_elements(const req::declares<family::elements<T>> auto& e) {
        return slice<const T>(e);
    }

    // The keep form for elements (DESIGN 887, 888): the family and the span,
    // as text and bytes take theirs. Which half an argument reaches, told
    // by the result's type, and what each half keeps: the member's slice
    // with the owner it has, a copy of the span's elements in a vector
    struct FamilyHalf {};
    struct SpanHalf {};

    template<class T>
    constexpr FamilyHalf elements_half(const req::declares<family::elements<T>> auto&) noexcept { return {}; }

    template<class T>
    constexpr SpanHalf elements_half(span<const T>) noexcept { return {}; }

    template<class T>
    slice<const T> keep_elements_pair(const req::declares<family::elements<T>> auto& e) {
        return slice<const T>(e);
    }

    template<class T>
    slice<const T> keep_elements_pair(span<const T> e) {
        return vector<T>(from_range, e);
    }

    template<class X> concept TakenAsText = requires(const X& x) { length_through_slice(x); };
    template<class X> concept TakenAsBytes = requires(const X& x) { bytes_count(x); };
    template<class X, class T = int> concept ReachesFamilyHalf = requires(const X& x) { { elements_half<T>(x) } -> std::same_as<FamilyHalf>; };
    template<class X, class T = int> concept ReachesSpanHalf = requires(const X& x) { { elements_half<T>(x) } -> std::same_as<SpanHalf>; };
    template<class X, class T = int> concept TakenAsElements = ReachesFamilyHalf<X, T> || ReachesSpanHalf<X, T>;
    template<class T> concept BracedListTakenAsElements = requires(T t) { elements_half<T>({t, t, t}); };
    template<class X> concept HasSpan = requires(const X& x) { x.as_span(); };
    template<class X> concept HasView = requires(const X& x) { x.as_string_view(); };
    template<class X> concept HasAt = requires(const X& x) { x.at(0); };
    template<class X> concept HasString = requires(const X& x) { { x.as_string() } -> std::same_as<string>; };
    template<class X> concept HasSlice = requires(const X& x) { { x.as_slice() } -> std::same_as<string_slice>; };
    template<class X> concept Denies = requires(const X& x) { decision<int>::deny(x); decision<void>::deny(x); };
}

template<>
struct sgcl::family_traits<VendorText> {
    using families = sgcl::families<family::text>;
};

// Every member of text, and what text implies
static_assert(req::declares<string, family::text> && req::declares<string, family::bytes> && req::declares<string, family::contiguous<char>> && req::declares<string, family::enumerable<>>);
static_assert(req::declares<const string&, family::text> && req::declares<string&&, family::text>);
static_assert(req::declares<string_slice, family::text> && req::declares<string_slice, family::bytes> && req::declares<string_slice, family::contiguous<char>> && req::declares<string_slice, family::elements<char>> && req::declares<string_slice, family::elements<>>);
static_assert(req::declares<MinString, family::text> && req::declares<MinSlice, family::text> && req::declares<MinViewString, family::text>);
static_assert(req::declares<Built, family::text> && req::declares<Kept, family::text> && req::declares<Viewed, family::text> && req::declares<VendorText, family::text>);
// bytes by implication needs the contract: stable characters give as_span(), a text built per call has none
static_assert(req::declares<Kept, family::bytes> && req::declares<Viewed, family::bytes> && !req::declares<MinViewString, family::bytes>);   // a view beside as_string() without the provider: no as_span()
static_assert(!req::declares<Built, family::bytes> && !req::declares<MinString, family::bytes> && !req::declares<MinSlice, family::bytes> && !req::declares<VendorText, family::bytes>);
// Every member of bytes
static_assert(req::declares<slice<const byte>, family::bytes> && req::declares<vector<byte>, family::bytes> && req::declares<array<byte, 4>, family::bytes> && req::declares<array<byte, 0>, family::bytes>);
static_assert(req::declares<dynamic_array<byte>, family::bytes> && req::declares<inplace_vector<byte, 4>, family::bytes> && req::declares<MinBytes, family::bytes> && req::declares<OwnedBytes, family::bytes>);
static_assert(!req::declares<slice<byte>, family::bytes> && !req::declares<slice<const byte>, family::text> && !req::declares<vector<byte>, family::text> && !req::declares<MinBytes, family::text>);
// Every member of elements<T>, by kind and without
static_assert(req::declares<vector<int>, family::elements<int>> && req::declares<vector<int>, family::elements<>> && !req::declares<vector<int>, family::elements<char>> && !req::declares<vector<int>, family::bytes>);
static_assert(req::declares<dynamic_array<int>, family::elements<int>>);
// an array and an inplace_vector keep their elements inline, where no owner is
// known: they give a span and are no member of elements (DESIGN 825)
static_assert(!req::declares<array<int, 3>, family::elements<int>> && !req::declares<array<int, 0>, family::elements<int>> && !req::declares<inplace_vector<int, 4>, family::elements<int>>);
static_assert(req::declares<vector<byte>, family::elements<byte>> && req::declares<slice<int>, family::elements<int>> && req::declares<slice<const int>, family::elements<int>> && req::declares<slice<byte>, family::elements<byte>>);
static_assert(req::declares<MinElements, family::elements<int>> && req::declares<MinElements, family::elements<>> && !req::declares<MinElements, family::elements<long>>);
static_assert(!req::declares<string, family::elements<char>> && !req::declares<deque<int>, family::elements<>> && !req::declares<list<int>, family::elements<>>);
// Outside the families
static_assert(!req::declares<string_view, family::text> && !req::declares<std::string, family::text> && !req::declares<std::string_view, family::text> && !req::declares<std::vector<char>, family::text>);
static_assert(!req::declares<vector<char>, family::text> && !req::declares<slice<char>, family::text> && !req::declares<const char*, family::text> && !req::declares<int, family::text>);
static_assert(!req::declares<u32string, family::text> && !req::declares<u16string, family::bytes> && req::declares<u32string, family::contiguous<char32_t>> && !req::declares<slice<const char16_t>, family::text>);
static_assert(!req::declares<LookAlike, family::text> && !req::declares<LookAlike, family::bytes> && !req::declares<LookAlike, family::elements<>>);
static_assert(!req::declares<ListedWithoutContract, family::text> && !req::declares<ListedWithoutContract, family::bytes> && !req::declares<ListedWithoutContract, family::elements<int>>);
static_assert(!req::declares<std::vector<byte>, family::bytes> && !req::declares<std::array<byte, 4>, family::bytes> && !req::declares<std::span<const byte>, family::bytes>);
static_assert(TakenAsText<string> && TakenAsText<string_slice> && TakenAsText<Built> && TakenAsText<MinString> && TakenAsText<VendorText> && !TakenAsText<string_view> && !TakenAsText<LookAlike> && !TakenAsText<MinBytes>);
static_assert(TakenAsBytes<string> && TakenAsBytes<Viewed> && TakenAsBytes<MinBytes> && TakenAsBytes<vector<byte>> && !TakenAsBytes<Built> && !TakenAsBytes<vector<int>> && !TakenAsBytes<std::string>);
// The keep form for elements (DESIGN 887): a member reaches the family half,
// an exact match, where the old pair of slice<const T> and span<const T>
// was ambiguous for a vector, a dynamic_array and a mutable slice (one
// user-defined conversion to each); memory without an owner, which declares
// nothing, reaches the span half alone; what converts to neither is refused
static_assert(ReachesFamilyHalf<vector<int>> && ReachesFamilyHalf<dynamic_array<int>> && ReachesFamilyHalf<slice<int>> && ReachesFamilyHalf<slice<const int>> && ReachesFamilyHalf<MinElements>);
static_assert(ReachesSpanHalf<array<int, 3>> && ReachesSpanHalf<array<int, 0>> && ReachesSpanHalf<inplace_vector<int, 4>>);
static_assert(ReachesSpanHalf<std::vector<int>> && ReachesSpanHalf<std::array<int, 3>> && ReachesSpanHalf<int[3]> && ReachesSpanHalf<span<const int>> && ReachesSpanHalf<span<int>>);
static_assert(!TakenAsElements<tracked_ptr<array<int, 3>>> && !BracedListTakenAsElements<int>);
static_assert(!TakenAsElements<vector<long>> && !TakenAsElements<string> && ReachesFamilyHalf<vector<char>, char> && ReachesSpanHalf<string, char>);   // the kind is the element type; a string is no member of elements<char>, and reaches the span as contiguous memory
// The provider's forms: derived where the class lacks them, with no view, no
// span and no reference into a text built per call
static_assert(HasString<Built> && HasString<Kept> && HasString<Viewed> && HasSlice<Built> && HasSlice<Kept> && HasSlice<Viewed>);
static_assert(!HasSpan<Built> && HasSpan<Kept> && HasSpan<Viewed> && HasSpan<string> && HasSpan<string_slice> && HasSpan<slice<const byte>> && HasSpan<vector<byte>> && !HasSpan<vector<int>> && !HasSpan<slice<int>>);
static_assert(!HasView<Built> && HasView<Kept> && HasView<Viewed> && !HasAt<Built> && HasAt<Kept> && HasAt<Viewed>);
static_assert(std::is_convertible_v<Kept, string_view> && std::is_convertible_v<Viewed, string_view> && !std::is_convertible_v<Built, string_view>);
static_assert(std::is_same_v<decltype(std::declval<const string&>().as_string_view()), string_view> && std::is_same_v<decltype(std::declval<const string_slice&>().as_string_view()), string_view>);
static_assert(std::is_same_v<decltype(std::declval<const u16string&>().as_string_view()), std::u16string_view> && std::is_same_v<decltype(std::declval<const string&>().as_span()), span<const byte>>);
// slice<const T> from a member of its family, and from nothing else
static_assert(std::is_constructible_v<string_slice, string> && std::is_convertible_v<string, string_slice> && std::is_constructible_v<string_slice, Built> && std::is_constructible_v<string_slice, MinString> && std::is_constructible_v<string_slice, MinSlice> && std::is_constructible_v<string_slice, Viewed> && std::is_constructible_v<string_slice, VendorText>);
static_assert(std::is_constructible_v<slice<const byte>, string> && std::is_constructible_v<slice<const byte>, string_slice> && std::is_constructible_v<slice<const byte>, Viewed> && std::is_constructible_v<slice<const byte>, MinBytes> && std::is_constructible_v<slice<const byte>, OwnedBytes> && std::is_constructible_v<slice<const byte>, vector<byte>> && std::is_constructible_v<slice<const byte>, array<byte, 2>>);
static_assert(std::is_constructible_v<slice<const int>, vector<int>> && !std::is_constructible_v<slice<const int>, array<int, 3>> && std::is_constructible_v<slice<const int>, dynamic_array<int>> && !std::is_constructible_v<slice<const int>, inplace_vector<int, 4>> && std::is_constructible_v<slice<const int>, MinElements> && std::is_constructible_v<string_slice, vector<char>>);
// The constructor from a member is explicit exactly where the construction
// may allocate (DESIGN 887, 889): a member whose as_slice() is its own stays
// implicit (the slice shares its owner), and so does a text's characters as
// bytes; a member with no as_slice() (bytes copied, a string built) or with
// only the provider's derived one (which may build a string) is constructible
// and not convertible — the copy is spelled at the call
static_assert(std::is_convertible_v<string, string_slice> && std::is_convertible_v<MinSlice, string_slice> && std::is_convertible_v<Kept, string_slice> && std::is_convertible_v<MinElements, slice<const int>> && std::is_convertible_v<OwnedBytes, slice<const byte>>);
static_assert(std::is_convertible_v<vector<byte>, slice<const byte>> && std::is_convertible_v<dynamic_array<byte>, slice<const byte>> && std::is_convertible_v<vector<int>, slice<const int>> && std::is_convertible_v<dynamic_array<int>, slice<const int>> && std::is_convertible_v<vector<char>, string_slice>);
static_assert(std::is_convertible_v<string, slice<const byte>> && std::is_convertible_v<string_slice, slice<const byte>> && std::is_convertible_v<Kept, slice<const byte>>);   // text to bytes
static_assert(!std::is_convertible_v<Built, string_slice> && !std::is_convertible_v<Viewed, string_slice> && !std::is_convertible_v<MinString, string_slice> && !std::is_convertible_v<MinViewString, string_slice> && !std::is_convertible_v<VendorText, string_slice>);
static_assert(!std::is_convertible_v<Viewed, slice<const byte>> && !std::is_convertible_v<MinBytes, slice<const byte>> && !std::is_convertible_v<array<byte, 2>, slice<const byte>> && !std::is_convertible_v<array<byte, 0>, slice<const byte>> && !std::is_convertible_v<inplace_vector<byte, 4>, slice<const byte>>);
static_assert(std::is_constructible_v<string_slice, MinViewString> && std::is_constructible_v<slice<const byte>, array<byte, 0>> && std::is_constructible_v<slice<const byte>, inplace_vector<byte, 4>>);
static_assert(std::is_convertible_v<DerivedElements, slice<const int>> && std::is_convertible_v<DerivedKept, string_slice> && std::is_convertible_v<DerivedKept, slice<const byte>>);
static_assert(std::is_constructible_v<string_slice, DerivedViewed> && !std::is_convertible_v<DerivedViewed, string_slice> && !std::is_convertible_v<DerivedViewed, slice<const byte>>);
static_assert(!std::is_constructible_v<string_slice, vector<int>> && !std::is_constructible_v<slice<const int>, string> && !std::is_constructible_v<slice<const byte>, Built> && !std::is_constructible_v<slice<const byte>, MinString> && !std::is_constructible_v<slice<int>, const vector<int>&> && !std::is_constructible_v<slice<const int>, MinBytes> && !std::is_constructible_v<string_slice, LookAlike>);
// string from a member (implicit), from bytes (explicit: a member that is not a text, or a span)
static_assert(std::is_convertible_v<Built, string> && std::is_convertible_v<Kept, string> && std::is_convertible_v<Viewed, string> && std::is_convertible_v<MinString, string> && std::is_convertible_v<MinSlice, string> && std::is_convertible_v<VendorText, string>);
static_assert(std::is_constructible_v<string, MinBytes> && !std::is_convertible_v<MinBytes, string> && std::is_constructible_v<string, vector<byte>> && std::is_constructible_v<string, slice<const byte>> && std::is_constructible_v<string, span<const byte>> && std::is_constructible_v<string, std::vector<byte>>);
// The handle protocol holds (atomic<string>): one word, standard layout
static_assert(req::handle<string> && !req::handle<string_slice> && sizeof(string) == sizeof(void*) && std::is_standard_layout_v<string>);

namespace {
    // Every operation of text through the form, on a member: what a function
    // over the family can do (a slice of it, a string of it) and the result
    void every_text_operation(const req::declares<family::text> auto& t, string_view expected) {
        EXPECT_EQ(length_through_slice(t), expected.size());
        EXPECT_EQ(whole(t), expected);
        EXPECT_EQ(string_slice(t).as_string_view(), expected);
        EXPECT_EQ(string_slice(t), string(expected));
        EXPECT_TRUE(string_slice(t).owner() || expected.empty());   // every slice of a member has its owner (or is empty)
    }

    // Every operation of the provider's read side, on a member that derives it
    template<class T>
    void every_provider_operation(const T& t, string_view expected) {
        EXPECT_EQ(t.length(), expected.size());
        EXPECT_EQ(t.as_string(), string(expected));
        EXPECT_EQ(t.as_slice().as_string_view(), expected);
        EXPECT_TRUE(t.is_string());
        EXPECT_EQ(t.str(), std::string(expected));
        EXPECT_EQ(t.compare(expected), 0);
        EXPECT_TRUE(t.starts_with(expected.substr(0, 1)) || expected.empty());
        EXPECT_TRUE(t.ends_with(expected.substr(expected.empty() ? 0 : expected.size() - 1)) || expected.empty());
        EXPECT_EQ(t.contains(expected), true);
        EXPECT_EQ(t.find(expected), 0u);
        EXPECT_EQ(t.rfind(expected), 0u);
        EXPECT_EQ(t.find_first_of(expected), expected.empty() ? string::npos : 0u);
        EXPECT_EQ(t.find_last_of(expected), expected.empty() ? string::npos : expected.size() - 1);
        EXPECT_EQ(t.find_first_not_of(expected), string::npos);
        EXPECT_EQ(t.find_last_not_of(expected), string::npos);
        EXPECT_EQ(t.rune_count(), utf8::count(expected));
        EXPECT_TRUE(t.is_valid_utf8());
        EXPECT_TRUE(t.equal_fold(expected));
        EXPECT_EQ(t.runes().count(), utf8::count(expected));
        EXPECT_TRUE(t == expected);
        EXPECT_TRUE(t == string(expected));
        EXPECT_TRUE(string(expected) == t);
        EXPECT_TRUE(t == std::string(expected));
        EXPECT_FALSE(t < expected);
        EXPECT_EQ(t <=> expected, std::strong_ordering::equal);
        char out[32] = {};
        EXPECT_EQ(t.copy(out, sizeof out), expected.size());
        EXPECT_EQ(std::string_view(out, expected.size()), expected);
        if (!expected.empty()) {
            auto [c, n] = t.decode(0);
            EXPECT_EQ(c, char32_t(static_cast<unsigned char>(expected[0])));
            EXPECT_EQ(n, 1u);
        }
    }
}

TEST(FamiliesData_Tests, EveryOperationOfTextThroughTheForm) {
    string s = "hello world";
    every_text_operation(s, "hello world");
    every_text_operation(s.as_slice(6), "world");
    every_text_operation(s.as_slice(), "hello world");
    every_text_operation(MinString{"min"}, "min");
    every_text_operation(MinSlice{s.as_slice(0, 5)}, "hello");
    every_text_operation(MinViewString{"view"}, "view");
    every_text_operation(Built{{}, 42}, "42");
    every_text_operation(Kept{{}, s.as_slice(6)}, "world");
    every_text_operation(Viewed{}, "abc");
    every_text_operation(VendorText{"vendor"}, "vendor");
    every_text_operation(string(), "");
    every_text_operation(string_slice(), "");
    every_text_operation(MinString{""}, "");
    every_text_operation(Built{{}, 0}, "0");
}

TEST(FamiliesData_Tests, EveryOperationOfTheProviderOnEveryMember) {
    string s = "hello world";
    every_provider_operation(s, "hello world");
    every_provider_operation(s.as_slice(6), "world");
    every_provider_operation(Built{{}, 42}, "42");
    every_provider_operation(Kept{{}, s.as_slice(6)}, "world");
    every_provider_operation(Viewed{}, "abc");
    every_provider_operation(string(), "");
    every_provider_operation(string_slice(), "");
    // the forms over stable characters: a view, a span, a reference
    Kept k{{}, s.as_slice()};
    Viewed v;
    EXPECT_EQ(string_view(k), "hello world");
    EXPECT_EQ(k.as_string_view(), "hello world");
    EXPECT_EQ(v.at(1), 'b');
    EXPECT_THROW(v.at(3), out_of_range);
    EXPECT_EQ(k.as_span().size(), 11u);
    EXPECT_EQ(reinterpret_cast<const char*>(k.as_span().data()), s.data());
    EXPECT_EQ(v.as_span().size(), 3u);
    EXPECT_EQ(reinterpret_cast<const char*>(v.as_span().data()), v.chars);
    EXPECT_EQ(reinterpret_cast<const char*>(s.as_span().data()), s.data());
    EXPECT_EQ(s.as_span().size(), s.size());
    EXPECT_EQ(string_slice(s).as_span().data(), s.as_span().data());
    // the string's own view and the provider's form (k: own slice, no own view) over the same characters
    EXPECT_EQ(s.as_string_view().data(), k.as_string_view().data());
    EXPECT_EQ(s.as_string_view(), string_view(s.data(), s.size()));
    EXPECT_EQ(s.as_slice(6).as_string_view(), "world");
}

TEST(FamiliesData_Tests, TheDerivedFormsAndTheirCosts) {
    string s = "hello world";
    // a string's as_string() is itself; a slice of the whole of a string shares
    // its object; a piece is copied
    EXPECT_EQ(s.as_string().object(), s.object());
    EXPECT_EQ(string(s.as_slice()).object(), s.object());
    EXPECT_EQ(s.as_slice().as_string().object(), s.object());
    EXPECT_NE(s.as_slice(6).as_string().object(), s.object());
    EXPECT_EQ(s.as_slice(6).as_string(), "world");
    // an own slice of the whole string: as_string() shares; of a piece: a copy
    Kept whole_kept{{}, s.as_slice()}, piece_kept{{}, s.as_slice(6)};
    EXPECT_EQ(whole_kept.as_string().object(), s.object());
    EXPECT_NE(piece_kept.as_string().object(), s.object());
    EXPECT_EQ(piece_kept.as_string(), "world");
    EXPECT_EQ(string(whole_kept).object(), s.object());
    EXPECT_EQ(string_slice(whole_kept).owner().get(), s.object());
    // as_string() alone: as_slice() is a slice of the string built, which it
    // holds; a string of the member is what it builds
    Built b{{}, 42};
    string_slice bs = b.as_slice();
    EXPECT_TRUE(bs.owner());
    EXPECT_EQ(bs, "42");
    EXPECT_NE(bs.owner().get(), b.as_slice().owner().get());   // built again on each call
    EXPECT_EQ(string(b), "42");
    EXPECT_EQ(string_slice(b).as_string_view(), "42");
    // a view alone: as_string() a copy, as_slice() through a new string each time
    Viewed v;
    EXPECT_EQ(v.as_string(), "abc");
    EXPECT_NE(v.as_string().object(), v.as_string().object());
    EXPECT_TRUE(v.as_slice().owner());
    EXPECT_NE(v.as_slice().owner().get(), v.as_slice().owner().get());
    EXPECT_EQ(string(v), "abc");
    // the contract-only classes through the two constructors
    MinString ms{"min"};
    MinSlice msl{s.as_slice()};
    MinViewString mvs{"view"};
    EXPECT_EQ(string(msl).object(), s.object());
    EXPECT_EQ(string_slice(msl).owner().get(), s.object());
    EXPECT_EQ(string(ms), "min");
    EXPECT_TRUE(string_slice(ms).owner());
    EXPECT_EQ(string_slice(mvs).as_string_view(), "view");
    // bytes: an own as_slice() shares, a span alone is copied
    OwnedBytes ob{vector<byte>(5, byte{7})};
    MinBytes mb;
    slice<const byte> from_own = ob, from_span(mb);   // the copy spelled (DESIGN 889)
    EXPECT_EQ(from_own.owner().get(), ob.data.as_slice().owner().get());
    EXPECT_EQ(from_own.data(), ob.as_span().data());
    EXPECT_TRUE(from_span.owner());
    EXPECT_NE(from_span.data(), mb.data);
    EXPECT_EQ(from_span.size(), 4u);
    EXPECT_EQ(std::memcmp(from_span.data(), mb.data, 4), 0);
    EXPECT_EQ(bytes_count(ob), 5u);
    EXPECT_EQ(bytes_count(mb), 4u);
    EXPECT_EQ(bytes_count(s), 11u);
    EXPECT_EQ(keep_bytes(s).owner().get(), s.object());
    EXPECT_EQ(keep_bytes(s.as_slice(6)).owner().get(), s.object());
    EXPECT_TRUE(keep_bytes(Viewed{}).owner());
    // elements: the member's own slice, with the owner the member has
    vector<int> vi = {1, 2, 3};
    EXPECT_EQ(keep_elements<int>(vi).owner().get(), vi.as_slice().owner().get());
    EXPECT_EQ(keep_elements<int>(vi).size(), 3u);
    dynamic_array<int> da(2, 9);
    EXPECT_TRUE(keep_elements<int>(da).owner());
    MinElements me{vector<int>{7, 8}};
    EXPECT_EQ(keep_elements<int>(me).size(), 2u);
    EXPECT_TRUE(keep_elements<int>(me).owner());
    // a string past the size classes: a slice of the whole of it and a string
    // of that slice are the same object (DESIGN 679)
    string big(49952, 'x');
    EXPECT_EQ(string(string_slice(big)).object(), big.object());
    EXPECT_EQ(string(Kept{{}, big.as_slice()}).object(), big.object());
}

TEST(FamiliesData_Tests, ASliceFromEveryMember) {
    string s = "text";
    vector<byte> vb(3, byte{1});
    array<byte, 2> ab = {byte{2}, byte{3}};
    dynamic_array<byte> db(4, byte{4});
    inplace_vector<byte, 4> ib = {byte{5}};
    vector<int> vi = {4, 5};
    vector<char> vc = {'a', 'b'};
    // implicit for an own as_slice() (s, MinSlice), spelled where the provider
    // derives it or the class has none (DESIGN 889)
    string_slice t1 = s, t2(Viewed{}), t3(Built{{}, 7}), t4(MinString{"m"}), t5 = MinSlice{s.as_slice(1)}, t6(VendorText{"v"});
    EXPECT_EQ(t1.owner().get(), s.object());
    EXPECT_EQ(t2, "abc");
    EXPECT_EQ(t3, "7");
    EXPECT_EQ(t4, "m");
    EXPECT_EQ(t5.owner().get(), s.object());
    EXPECT_EQ(t6, "v");
    EXPECT_TRUE(t2.owner() && t3.owner() && t4.owner() && t6.owner());
    slice<const byte> b1 = s, b2 = vb, b3(ab), b4 = db, b5(ib), b6 = t1, b7 = Kept{{}, s.as_slice()}, b8(MinBytes{});
    EXPECT_EQ(b1.owner().get(), s.object());
    EXPECT_EQ(b1.size(), 4u);
    EXPECT_EQ(b2.data(), vb.as_slice().data());
    EXPECT_EQ(b3.size(), 2u);
    EXPECT_TRUE(b3.owner());                     // an array's bytes copied into a buffer of their own
    EXPECT_NE(static_cast<const void*>(b3.data()), static_cast<const void*>(ab.data()));
    EXPECT_EQ(b4.size(), 4u);
    EXPECT_TRUE(b4.owner());
    EXPECT_EQ(b5.size(), 1u);
    EXPECT_EQ(b6.owner().get(), s.object());
    EXPECT_EQ(b7.owner().get(), s.object());
    EXPECT_EQ(b8.size(), 4u);
    slice<const int> e1 = dynamic_array<int>(3, 1), e2 = vi, e3 = MinElements{vector<int>{9}};
    EXPECT_EQ(e1.size(), 3u);
    EXPECT_EQ(e2.size(), 2u);
    EXPECT_EQ(e3[0], 9);
    string_slice c1 = vc;   // a text slice over a vector's characters: elements<char>, the buffer kept
    EXPECT_EQ(c1, "ab");
    EXPECT_EQ(c1.owner().get(), vc.as_slice().owner().get());
    // through direct-initialization too, and the same in a parameter
    string_slice d1(s);
    slice<const byte> d2(vb);
    EXPECT_EQ(d1.owner().get(), s.object());
    EXPECT_EQ(d2.size(), 3u);
    auto takes_text = [](const string_slice& t) { return t.size(); };
    auto takes_bytes = [](const slice<const byte>& b) { return b.size(); };
    EXPECT_EQ(takes_text(s), 4u);
    EXPECT_EQ(takes_text(string_slice(Viewed{})), 3u);   // a derived as_slice(): the copy spelled at the call (DESIGN 889)
    EXPECT_EQ(takes_bytes(s), 4u);
    EXPECT_EQ(takes_bytes(vb), 3u);
    EXPECT_EQ(takes_bytes(slice<const byte>(MinBytes{})), 4u);
}

TEST(FamiliesData_Tests, ElementsKeptThroughTheFamilyAndTheSpan) {
    // the family half keeps the member's own slice: the same owner, the
    // same elements, no copy; the span half copies into a vector of its own
    vector<int> vi = {1, 2, 3};
    slice<const int> shared = keep_elements_pair<int>(vi);
    EXPECT_EQ(shared.owner().get(), vi.as_slice().owner().get());
    EXPECT_EQ(shared.data(), vi.as_slice().data());
    EXPECT_EQ(shared.size(), 3u);
    dynamic_array<int> da(2, 9);
    EXPECT_EQ(keep_elements_pair<int>(da).owner().get(), da.as_slice().owner().get());
    EXPECT_EQ(keep_elements_pair<int>(vi.as_slice(1)).data(), vi.as_slice().data() + 1);
    MinElements me{vector<int>{7, 8}};
    EXPECT_EQ(keep_elements_pair<int>(me).owner().get(), me.values.as_slice().owner().get());
    array<int, 2> fixed = {4, 5};
    slice<const int> copied = keep_elements_pair<int>(fixed);
    EXPECT_TRUE(copied.owner());
    EXPECT_NE(static_cast<const void*>(copied.data()), static_cast<const void*>(fixed.data()));
    EXPECT_EQ(copied.size(), 2u);
    EXPECT_EQ(copied[1], 5);
    std::vector<int> plain = {6};
    slice<const int> of_plain = keep_elements_pair<int>(plain);
    EXPECT_TRUE(of_plain.owner());
    EXPECT_NE(of_plain.data(), plain.data());
    EXPECT_EQ(of_plain[0], 6);
    int stack[3] = {1, 2, 3};
    EXPECT_EQ(keep_elements_pair<int>(stack).size(), 3u);
    EXPECT_TRUE(keep_elements_pair<int>(array<int, 0>{}).empty());
}

namespace {
    struct User {
        int id = 0;
        string name;
    };

    template<class S>
    concept SplitsBy = requires(const string& text, const S& sep) { text.split(sep); };

    template<class R>
    concept DeniesWith = requires(const R& reason) { decision<void>::deny(reason); decision<string>::deny(reason, 1); };
}

TEST(FamiliesData_Tests, TheKeepFormsWithEveryFormOfArgument) {
    // split: the separator kept as a const string& (DESIGN 1025): a string's
    // object shared; a slice, a std::string, a text of the family made a
    // string at the call; a literal or an array read by its own overload; a
    // view only spelled as string(sv)
    string csv = "a, b, c", sep = ", ", s = "hello world";
    char array_sep[3] = {',', ' ', '\0'};
    char brim[2] = {',', ' '};   // no NUL: read to its end
    EXPECT_EQ(vector<string>(from_range, csv.split(sep)).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(", ")).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(sep.as_slice())).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(std::string(", "))).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(string(std::string_view(", ")))).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(array_sep)).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(brim)).size(), 3u);   // the array read to its end, not past it
    EXPECT_EQ(decision<string>::deny(brim).reason, ", ");
    EXPECT_EQ(vector<string>(from_range, csv.split(Viewed{})).size(), 1u);
    EXPECT_EQ(vector<string>(from_range, csv.split(MinString{", "})).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(',')).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(U',')).size(), 3u);
    EXPECT_EQ(vector<string>(from_range, csv.split(string())).size(), 7u);   // an empty separator: the characters
    EXPECT_EQ(vector<string>(from_range, csv.split("")).size(), 7u);
    EXPECT_EQ(vector<string>(from_range, csv.split(sep, 2)).size(), 2u);
    string long_sep = "<-- a separator of more than sixteen bytes -->";
    string text_with = "x" + long_sep + "y";
    EXPECT_EQ(vector<string>(from_range, text_with.split(long_sep)).size(), 2u);
    EXPECT_EQ(vector<string>(from_range, text_with.split(string(long_sep.as_string_view()))).size(), 2u);
    // deny: the reason kept as a const string& (DESIGN 1025); a string's
    // object shared
    auto d1 = decision<string>::deny("administrators only", 403);
    auto d2 = decision<string>::deny(s, 550);
    auto d3 = decision<string>::deny(std::string("std"), 1);
    auto d4 = decision<string>::deny(s.as_slice(6), 2);
    auto d5 = decision<string>::deny(Viewed{}, 3);
    auto d6 = decision<void>::deny(s);
    auto d7 = decision<void>::deny("why", 4);
    auto d8 = decision<void>::deny(Built{{}, 5});
    EXPECT_EQ(d1.reason, "administrators only");
    EXPECT_EQ(d1.code, 403);
    EXPECT_EQ(d2.reason.object(), s.object());
    EXPECT_EQ(d2.code, 550);
    EXPECT_EQ(d3.reason, "std");
    EXPECT_EQ(d4.reason, "world");
    EXPECT_EQ(d5.reason, "abc");
    EXPECT_EQ(d6.reason.object(), s.object());
    EXPECT_EQ(d6.code, 0);
    EXPECT_EQ(d7.reason, "why");
    EXPECT_EQ(d8.reason, "5");
    EXPECT_EQ(d1.verdict, verdict::deny);
    EXPECT_EQ(decision<string>::deny("", 0).reason, "");
    // noexcept where the string made of the member is: a string's word
    // always; a class's own noexcept as_string() or as_slice(); not a text
    // slice or a derived form (length_error past max_size()), nor a built
    // as_string() that may throw, whose exception reaches the caller
    string_slice piece = s.as_slice();
    static_assert(noexcept(decision<string>::deny(s)) && noexcept(decision<void>::deny(s)) && noexcept(decision<void>::deny(MinSlice{})) && noexcept(decision<void>::deny(Steady{})));
    static_assert(!noexcept(decision<void>::deny(piece)) && !noexcept(decision<void>::deny(Kept{})) && !noexcept(decision<void>::deny(Viewed{})) && !noexcept(decision<void>::deny(Built{})) && !noexcept(decision<void>::deny(MinString{})));
    static_assert(!noexcept(decision<void>::deny(Failing{})) && !noexcept(decision<string>::deny(Failing{})) && !noexcept(decision<string>::deny(Failing{}, 1)));
    EXPECT_THROW((void)decision<void>::deny(Failing{}), std::runtime_error);
    EXPECT_THROW((void)decision<string>::deny(Failing{}, 1), std::runtime_error);
    // a type that declares nothing: the traits answer false, no hard error
    static_assert(!std::is_constructible_v<decision<int>, Nothing> && !std::is_constructible_v<decision<void>, Nothing>);
    static_assert(!Denies<Nothing> && Denies<string> && Denies<Steady>);
    static_assert(!std::is_constructible_v<mapper_view<User>::entry, Nothing, int User::*> && !std::is_constructible_v<mapper<User>::entry, Nothing, int User::*>);
    // entry: braces with a literal, a string, a std::string, a member; a view
    // spelled string(sv), the name kept as a const string& (DESIGN 1025)
    string id = "id";
    std::string std_name = "n3";
    mapper_view<User> view({{id, &User::id}, {"name", &User::name}, {string(string_view("n2")), &User::name}, {std_name, &User::name}, {Viewed{}, &User::id}});
    mapper<User> m({{id, &User::id, &User::id}, {"name", &User::name, &User::name}, {string(string_view("n2")), &User::name}, {Viewed{}, &User::id}});
    EXPECT_TRUE(view.find("id").has_value());
    EXPECT_TRUE(view.find(std::string_view("name")).has_value());
    EXPECT_TRUE(view.find(id).has_value());
    EXPECT_TRUE(view.find(std_name).has_value() && view.find("n3").has_value());
    EXPECT_TRUE(view.find("n2").has_value());
    EXPECT_TRUE(view.find("abc").has_value());
    EXPECT_TRUE(m.find("abc").has_value());
    EXPECT_FALSE(m.find("missing").has_value());
    User u{7, "seven"};
    auto name = m.get_text(u, "name");
    ASSERT_TRUE(name);
    EXPECT_EQ(*name, "seven");
    auto text_set = m.set_text(u, "id", "8");
    ASSERT_TRUE(text_set);
    EXPECT_EQ(u.id, 8);
    auto by_string = m.set_text(u, id, string("9"));
    ASSERT_TRUE(by_string);
    EXPECT_EQ(u.id, 9);
    auto made = m.make("id", 3);
    ASSERT_TRUE(made);
    EXPECT_EQ(made->id, 3);
    auto missing = m.get_text(u, "missing");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().field(), "missing");
    // a string from bytes: a member that is not a text, a span, a std container through the span
    vector<byte> vb = {byte{'h'}, byte{'i'}};
    std::vector<byte> svb = {byte{'o'}, byte{'k'}};
    EXPECT_EQ(string(vb), "hi");
    EXPECT_EQ(string(vb.as_slice()), "hi");
    EXPECT_EQ(string(span<const byte>(vb.as_slice().data(), 2)), "hi");
    EXPECT_EQ(string(svb), "ok");
    EXPECT_EQ(string(MinBytes{}).size(), 4u);
    EXPECT_EQ(string(span<const byte>()), "");
    EXPECT_EQ(string(vector<byte>()), "");
    // the read-only parameters that became views: every text converts
    EXPECT_TRUE(duration::parse("1h").has_value());
    EXPECT_TRUE(duration::parse(string("1h")).has_value());
    EXPECT_TRUE(duration::parse(std::string("1h")).has_value());
    EXPECT_TRUE(duration::parse(s.as_slice(0, 0)).has_value() == false);
    EXPECT_EQ(duration("2s"), duration::parse("2s").value());
    EXPECT_EQ(duration(string("3s")), duration::parse("3s").value());
    EXPECT_EQ(float16("1.5"), float16(1.5f));
    EXPECT_EQ(float16(string("1.5")), float16(1.5f));
    EXPECT_EQ(bfloat16(std::string("2")), bfloat16(2.0f));
    EXPECT_THROW(duration(""), bad_expected_access<duration_error>);
    // the kept-text forms refuse a view, which would be copied unseen
    static_assert(!SplitsBy<std::string_view> && SplitsBy<string> && SplitsBy<std::string> && SplitsBy<string_slice> && SplitsBy<const char*> && SplitsBy<char>);
    static_assert(!DeniesWith<std::string_view> && DeniesWith<string> && DeniesWith<std::string> && DeniesWith<string_slice> && DeniesWith<const char*>);
    static_assert(!std::is_constructible_v<mapper_view<User>::entry, std::string_view, int User::*> && std::is_constructible_v<mapper_view<User>::entry, const string&, int User::*>);
    static_assert(!std::is_constructible_v<mapper<User>::entry, std::string_view, int User::*> && std::is_constructible_v<mapper<User>::entry, std::string, int User::*>);
}

TEST(FamiliesData_Tests, Boundaries) {
    // a default-constructed string and slice at every new member
    string e;
    string_slice es;
    EXPECT_EQ(e.as_string().object(), nullptr);
    EXPECT_TRUE(e.as_string().empty());
    EXPECT_EQ(e.as_string_view(), "");
    EXPECT_EQ(e.as_span().size(), 0u);
    EXPECT_TRUE(e.is_string());
    EXPECT_FALSE(string_slice(e).owner());
    EXPECT_FALSE(slice<const byte>(e).owner());
    EXPECT_TRUE(es.as_string().empty());
    EXPECT_EQ(es.as_string_view(), "");
    EXPECT_EQ(es.as_span().size(), 0u);
    EXPECT_TRUE(es.is_string());
    EXPECT_EQ(string(es).object(), nullptr);
    EXPECT_EQ(vector<string>(from_range, e.split(string())).size(), 0u);
    EXPECT_EQ(vector<string>(from_range, e.split("x")).size(), 0u);
    slice<const byte> eb;
    EXPECT_EQ(eb.as_span().size(), 0u);
    EXPECT_EQ(eb.as_span().data(), nullptr);
    vector<byte> ev;
    EXPECT_EQ(ev.as_span().size(), 0u);
    EXPECT_FALSE(slice<const byte>(ev).owner());
    array<byte, 0> ea;
    EXPECT_EQ(ea.as_span().size(), 0u);
    EXPECT_EQ(slice<const byte>(MinBytes{}).size(), 4u);
    struct EmptyBytes {
        using families = sgcl::families<family::bytes>;
        span<const byte> as_span() const noexcept { return {}; }
    };
    EXPECT_FALSE(slice<const byte>(EmptyBytes{}).owner());
    EXPECT_EQ(slice<const byte>(EmptyBytes{}).size(), 0u);
    EXPECT_EQ(string(EmptyBytes{}), "");
    // one character
    string one = "x";
    EXPECT_EQ(string_slice(one).size(), 1u);
    EXPECT_EQ(one.as_span().size(), 1u);
    EXPECT_EQ(string(one.as_slice()).object(), one.object());
    EXPECT_EQ(vector<string>(from_range, one.split(one)).size(), 2u);
    // a moved-from string is the same handle (a move copies the word)
    string moved_from = "kept";
    string moved_to = std::move(moved_from);
    EXPECT_EQ(moved_from.as_string().object(), moved_to.object());
    EXPECT_EQ(string_slice(moved_from).owner().get(), moved_to.object());
    EXPECT_EQ(moved_from.as_string_view(), "kept");
    // a text slice of a piece: its bytes are the piece's
    string s = "hello world";
    slice<const byte> piece = s.as_slice(6);
    EXPECT_EQ(piece.size(), 5u);
    EXPECT_EQ(reinterpret_cast<const char*>(piece.data()), s.data() + 6);
    // aliasing: a string made of its own slice, a slice made of itself
    string same = string(s.as_slice());
    EXPECT_EQ(same.object(), s.object());
    string_slice ss = s;
    ss = string_slice(ss);
    EXPECT_EQ(ss.owner().get(), s.object());
    // split with the text itself as the separator: two empty pieces
    EXPECT_EQ(vector<string>(from_range, s.split(s)).size(), 2u);
    // the wide strings keep the provider's read side and their own
    // as_string_view(), and compare among themselves and with a view
    u16string w = u"ab";
    EXPECT_EQ(w.as_string_view(), std::u16string_view(u"ab"));
    EXPECT_TRUE(w == w.as_slice());
    EXPECT_TRUE(w.as_slice() == w);
    EXPECT_TRUE(w == std::u16string_view(u"ab"));
    EXPECT_EQ(w.find(u'b'), 1u);
    u32string w32 = U"é";
    EXPECT_EQ(w32.length(), 1u);
    EXPECT_EQ(w32.as_span().size(), 4u);
}

TEST(FamiliesData_Tests, TheHandleProtocolOfStringHolds) {
    string s = "abc";
    atomic<string> shared(s);
    EXPECT_EQ(shared.load().object(), s.object());
    string from_member(Viewed{});
    shared.store(from_member);
    EXPECT_EQ(shared.load(), "abc");
    EXPECT_EQ(shared.load().object(), from_member.object());
    string previous = shared.exchange(string(Kept{{}, s.as_slice()}));
    EXPECT_EQ(previous.object(), from_member.object());
    EXPECT_EQ(shared.load().object(), s.object());
}
