//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <sgcl/core/array.h>
#include <sgcl/core/inplace_vector.h>

#include <array>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    struct Block {
        int values[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        char text[16] = "  hello world  ";
    };
}

// A slice always holds its owner (DESIGN 682, 825): memory without one (a
// C array, a std container, a span, a pointer and a length) makes no slice,
// in both directions of the constructor and the conversion
template<class S, class... A>
constexpr bool makes = std::is_constructible_v<S, A...>;

template<class C>
concept HasAsSlice = requires(C& c) { c.as_slice(); };

TEST(Slice_Tests, UnmanagedMemoryMakesNoSlice) {
    static_assert(sizeof(slice<int>) == 3 * sizeof(void*));
    static_assert(!makes<slice<int>, int (&)[4]>);
    static_assert(!makes<slice<const int>, const int (&)[4]>);
    static_assert(!makes<slice<int>, int*, int*>);
    static_assert(!makes<slice<int>, int*, size_t>);
    static_assert(!makes<slice<int>, std::vector<int>&>);
    static_assert(!makes<slice<const int>, const std::vector<int>&>);
    static_assert(!makes<slice<int>, std::array<int, 2>&>);
    static_assert(!makes<slice<const int>, const std::array<int, 2>&>);
    static_assert(!makes<slice<int>, std::span<int>>);
    static_assert(!makes<slice<const int>, std::span<const int>>);
    static_assert(!std::is_convertible_v<std::span<int>, slice<int>>);
    static_assert(!makes<slice<int>, std::nullptr_t>);
    // what remains: the owner given, another slice, a member of a data family
    static_assert(makes<slice<int>, const tracked_ptr<const void>&, int*, int*>);
    static_assert(makes<slice<int>, const tracked_ptr<const void>&, int*, size_t>);
    static_assert(makes<slice<const int>, const slice<int>&>);
    static_assert(makes<slice<const int>, const sgcl::vector<int>&>);
    sgcl::tracked_ptr b = make_tracked<Block>();
    slice<int> s(b, b->values, 4);
    EXPECT_EQ(s.owner().get(), b.get());
    EXPECT_EQ(s.size(), 4u);
    s[2] = 30;                                  // writable: the elements are T
    EXPECT_EQ(b->values[2], 30);
    std::span<const int> back = s;              // to a std span, for a std interface
    EXPECT_EQ(back.size(), 4u);
    EXPECT_EQ(back.data(), b->values);
    slice<int> empty;                           // the one slice without an owner: the empty one
    EXPECT_TRUE(empty.empty() && empty.owner() == nullptr && empty.begin() == empty.end());
    slice<const int> widened = s;               // T to const T, the owner carried over
    EXPECT_EQ(widened[2], 30);
    EXPECT_EQ(widened.owner(), s.owner());
}

// The constructor with the owner refuses a null owner with elements in
// every build (a mistake of the calling program, RULES §4 "Errors"):
// slice(owner, first, last) with no owner would be the removed (T*, n) under
// another spelling. A null owner with an empty range is the empty slice's
// equal; the constructors that remain run as their pages say
TEST(Slice_Tests, ANullOwnerWithElementsIsRefused) {
    int local[3] = {1, 2, 3};
    std::string text = "characters with no owner at all";
    constexpr bool owner_form_nothrow = noexcept(slice<int>(std::declval<const tracked_ptr<const void>&>(), static_cast<int*>(nullptr), static_cast<int*>(nullptr)));
    constexpr bool count_form_nothrow = noexcept(slice<int>(std::declval<const tracked_ptr<const void>&>(), static_cast<int*>(nullptr), size_t(0)));
    EXPECT_FALSE(owner_form_nothrow);
    EXPECT_FALSE(count_form_nothrow);
    EXPECT_THROW(slice<int>(tracked_ptr<const void>(), local, 3), std::invalid_argument);
    EXPECT_THROW(slice<int>(tracked_ptr<const void>(), local, local + 3), std::invalid_argument);
    EXPECT_THROW(slice<int>({}, local, local + 1), std::invalid_argument);
    EXPECT_THROW(string_slice(nullptr, text.data(), text.data() + text.size()), std::invalid_argument);
    sgcl::tracked_ptr b = make_tracked<Block>();
    EXPECT_THROW(slice<int>(tracked_ptr<const void>(), b->values, 4), std::invalid_argument);   // managed memory, no owner given
    try {
        [[maybe_unused]] slice<int> s(tracked_ptr<const void>(), local, 3);
        ADD_FAILURE() << "no refusal";
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string_view(e.what()).find("owner"), std::string_view::npos) << e.what();
    }
    // a null owner with nothing in the range: the empty slice
    slice<int> none(tracked_ptr<const void>(), local, local);
    EXPECT_TRUE(none.empty() && none.owner() == nullptr);
    slice<int> none_n(tracked_ptr<const void>(), local, size_t(0));
    EXPECT_TRUE(none_n.empty() && none_n.owner() == nullptr);
    // the constructors that remain
    slice<int> empty;
    EXPECT_TRUE(empty.empty() && empty.owner() == nullptr);
    slice<int> range(b, b->values, b->values + 4);
    slice<int> counted(b, b->values + 4, size_t(4));
    EXPECT_EQ(range.owner().get(), b.get());
    EXPECT_EQ(counted.owner().get(), b.get());
    EXPECT_EQ(range.size() + counted.size(), 8u);
    EXPECT_EQ(counted[0], 4);
    slice<const int> widened = range;
    EXPECT_EQ(widened.owner(), range.owner());
    EXPECT_EQ(widened.data(), range.data());
    string hello("hello, owner");
    string_slice chars = hello;
    slice<const byte> bytes = chars;
    EXPECT_EQ(bytes.owner(), chars.owner());
    EXPECT_EQ(static_cast<const void*>(bytes.data()), static_cast<const void*>(chars.data()));
    sgcl::vector<int> v = {7, 8, 9};
    slice<const int> of_family = v;
    EXPECT_EQ(of_family.size(), 3u);
    EXPECT_NE(of_family.owner(), nullptr);
    static_assert(!makes<slice<int>, std::nullptr_t>);
}

// An array (and an inplace_vector) keeps its elements in itself, where no
// owner is known: it gives a span, never a slice (DESIGN 825); an array in an
// object of its own gives a slice with that object as the owner
TEST(Slice_Tests, AnArrayGivesASpan) {
    static_assert(!makes<slice<int>, sgcl::array<int, 4>&>);
    static_assert(!makes<slice<const int>, const sgcl::array<int, 4>&>);
    static_assert(!std::is_convertible_v<sgcl::array<int, 4>&, slice<int>>);
    static_assert(!req::declares<sgcl::array<int, 4>, family::elements<int>>);
    static_assert(req::declares<sgcl::array<int, 4>, family::contiguous<int>>);
    static_assert(!req::declares<sgcl::array<int, 0>, family::elements<int>>);
    static_assert(!HasAsSlice<sgcl::array<int, 4>> && !HasAsSlice<inplace_vector<int, 4>>);
    sgcl::array<int, 4> a = {1, 2, 3, 4};
    span<int> s = a.as_span();
    EXPECT_EQ(s.data(), a.data());
    EXPECT_EQ(s.size(), 4u);
    s[1] = 20;
    EXPECT_EQ(a[1], 20);
    const sgcl::array<int, 4>& ca = a;
    static_assert(std::is_same_v<decltype(ca.as_span()), span<const int>>);
    auto sum = [](span<const int> v) { int n = 0; for (int x : v) n += x; return n; };
    EXPECT_EQ(sum(a), 1 + 20 + 3 + 4);            // a parameter of a span takes the array
    sgcl::array<int, 0> none;
    EXPECT_TRUE(none.as_span().empty());
    sgcl::tracked_ptr<sgcl::array<int, 4>> held = make_tracked<sgcl::array<int, 4>>(sgcl::array<int, 4>{5, 6, 7, 8});
    slice<int> of_held(held, held->data(), held->size());   // the array in an object of its own: the owner
    EXPECT_EQ(of_held.owner().get(), held.get());
    EXPECT_EQ(of_held[3], 8);
    // an array of bytes is a member of family::bytes (its contract is
    // as_span()): a slice of bytes made of it is a copy with an owner of its
    // own, and the constructor is explicit exactly there (DESIGN 887, 889):
    // a member whose as_slice() the provider derives by a copy is
    // constructible, not convertible; one whose as_slice() is its own, and
    // a text's characters as bytes, stay implicit
    static_assert(req::declares<sgcl::array<byte, 8>, family::bytes>);
    static_assert(std::is_constructible_v<slice<const byte>, sgcl::array<byte, 8>> && !std::is_convertible_v<sgcl::array<byte, 8>, slice<const byte>>);
    static_assert(std::is_constructible_v<slice<const byte>, sgcl::array<byte, 0>> && !std::is_convertible_v<sgcl::array<byte, 0>, slice<const byte>>);
    static_assert(std::is_constructible_v<slice<const byte>, sgcl::inplace_vector<byte, 4>> && !std::is_convertible_v<sgcl::inplace_vector<byte, 4>, slice<const byte>>);
    static_assert(std::is_convertible_v<sgcl::vector<byte>, slice<const byte>> && std::is_convertible_v<sgcl::dynamic_array<byte>, slice<const byte>>);
    static_assert(std::is_convertible_v<string, slice<const byte>> && std::is_convertible_v<string, string_slice> && std::is_convertible_v<string_slice, slice<const byte>>);
    static_assert(std::is_convertible_v<sgcl::vector<int>, slice<const int>> && std::is_convertible_v<sgcl::dynamic_array<int>, slice<const int>> && std::is_convertible_v<slice<int>, slice<const int>>);
    sgcl::array<byte, 8> bytes = {};
    bytes[3] = byte(7);
    slice<const byte> b(bytes);   // the copy spelled
    EXPECT_EQ(b.size(), 8u);
    EXPECT_NE(b.owner(), nullptr);
    EXPECT_NE(static_cast<const void*>(b.data()), static_cast<const void*>(bytes.data()));
    EXPECT_EQ(b[3], byte(7));
}

TEST(Slice_Tests, SubslicesShareTheOwner) {
    sgcl::tracked_ptr b = make_tracked<Block>();
    slice<int> s(b, b->values, 8);
    EXPECT_EQ(s.owner().get(), b.get());
    auto mid = s.subslice(2, 3);
    EXPECT_EQ(mid.size(), 3u);
    EXPECT_EQ(mid[0], 2);
    EXPECT_EQ(mid.owner(), s.owner());
    EXPECT_EQ(s.first(2).size(), 2u);
    EXPECT_EQ(s.last(2)[1], 7);
    EXPECT_EQ(s.subspan(6).size(), 2u);
    EXPECT_THROW(s.subslice(9), std::out_of_range);
    auto narrowed = s;
    narrowed.remove_prefix(1);
    narrowed.remove_suffix(1);
    EXPECT_EQ(narrowed.size(), 6u);
    EXPECT_EQ(narrowed.front(), 1);
    EXPECT_TRUE(std::equal(narrowed.rbegin(), narrowed.rend(), std::vector<int>{6, 5, 4, 3, 2, 1}.begin()));
    slice<int> other(b, b->values, 8);
    EXPECT_EQ(s, other);                        // the same range
    sgcl::tracked_ptr c = make_tracked<Block>();
    EXPECT_EQ(s, slice<int>(c, c->values, 8));  // equal elements, another range
    EXPECT_NE(mid, s);
}

TEST(Slice_Tests, TheOwnerIsKeptAlive) {
    settle_heap();
    EXPECT_EQ(Int::counter, 0u);
    struct Holder {
        Int items[4] = {Int(1), Int(2), Int(3), Int(4)};
    };
    slice<const Int> kept;
    off_frame([&] {
        sgcl::tracked_ptr h = make_tracked<Holder>();
        kept = slice<const Int>(h, h->items + 1, 2);   // the owner arrives by assignment: the slice roots it
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 4u);                // the holder lives: the slice is its only root
    off_frame([&] {                             // the reads off the test frame: a reference into the holder left in
        EXPECT_EQ(kept[0], 2);                  // a spilled word would root it under the conservative scan (TSan's
        EXPECT_EQ(kept[1], 3);                  // frames showed it)
        kept = slice<const Int>();
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 0u);                // and dies once no slice holds it
}

TEST(Slice_Tests, ADeadSliceInAContainerRootsNothing) {
    // The raw begin and end of a slice inside a managed buffer look like
    // pointers to the collector's map: the destructor nulls them, so a
    // slot a slice was destroyed in keeps no object alive
    settle_heap();
    struct Holder {
        Int items[2] = {Int(1), Int(2)};
    };
    sgcl::vector<slice<const Int>> slices;
    off_frame([&] {
        for (int i = 0; i < 3; ++i) {
            sgcl::tracked_ptr h = make_tracked<Holder>();
            slices.push_back(slice<const Int>(h, h->items, 2));
        }
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 6u);
    off_frame([&] {
        slices.clear();                         // the slots destroyed, their words null
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 0u);
}

TEST(Slice_Tests, TextSlicesHaveTheStringInterface) {
    sgcl::tracked_ptr b = make_tracked<Block>();
    string_slice t(b, b->text, std::strlen(b->text));
    EXPECT_EQ(t, "  hello world  ");
    auto trimmed = t.trim();
    EXPECT_EQ(trimmed, "hello world");
    EXPECT_EQ(trimmed.owner(), t.owner());      // trimming makes slices of the same owner
    EXPECT_EQ(t.trim_left(), "hello world  ");
    EXPECT_EQ(t.trim_right(), "  hello world");
    EXPECT_EQ(trimmed.trim_prefix("hello "), "world");
    EXPECT_EQ(trimmed.trim_suffix(" world"), "hello");
    EXPECT_EQ(trimmed.trim_prefix("x"), trimmed);
    EXPECT_TRUE(trimmed.starts_with("hello") && trimmed.ends_with('d') && trimmed.contains("lo w"));
    EXPECT_EQ(trimmed.find('o'), 4u);
    EXPECT_EQ(trimmed.rfind('o'), 7u);
    EXPECT_EQ(trimmed.find_first_of("xyzw"), 6u);
    EXPECT_EQ(trimmed.substr(6), "world");
    EXPECT_EQ(trimmed.substr(6).owner(), t.owner());
    EXPECT_THROW(trimmed.substr(12), std::out_of_range);
    EXPECT_EQ(trimmed.compare("hello world"), 0);
    EXPECT_TRUE(trimmed < "hello!" && (trimmed <=> "hello world") == 0);
    EXPECT_EQ(trimmed.str(), "hello world");
    std::string_view v = trimmed;               // to the std view
    EXPECT_EQ(v, "hello world");
    EXPECT_EQ(trimmed.at(0), 'h');
    EXPECT_THROW(trimmed.at(11), std::out_of_range);
    EXPECT_EQ(std::hash<string_slice>()(trimmed), string("hello world").hash());
    string s(trimmed);                          // a string of a slice that is not a string's: a copy
    EXPECT_EQ(s, "hello world");
    EXPECT_NE(s.object(), b.get());
    std::ostringstream out;
    out << trimmed;
    EXPECT_EQ(out.str(), "hello world");
}

TEST(Slice_Tests, BytesOfASlice) {
    sgcl::tracked_ptr b = make_tracked<Block>();
    slice<int> s(b, b->values, 8);
    auto bytes = as_bytes(s);
    static_assert(std::is_same_v<decltype(bytes), slice<const byte>>);
    EXPECT_EQ(bytes.size(), 8 * sizeof(int));
    EXPECT_EQ(bytes.owner(), s.owner());
    auto writable = as_writable_bytes(s);
    writable[4] = byte(9);                 // the low byte of values[1] on a little-endian machine
    EXPECT_EQ(b->values[1] & 0xFF, 9);
}

TEST(Slice_Tests, AnOwnedSliceOnAFreshThreadRegistersIt) {
    // A thread that never made a tracked_ptr receives an owned slice: the
    // assignment registers the thread's stack, so the slice roots the
    // object from there
    settle_heap();
    struct Holder {
        Int items[1] = {Int(7)};
    };
    sgcl::atomic<bool> ready = {false};
    sgcl::atomic<bool> go = {false};
    sgcl::root_ptr<Holder> shared;
    off_frame([&] {
        shared = make_tracked<Holder>();
    });
    std::thread t([&] {
        slice<const Int> local;
        local = slice<const Int>(shared.ptr(), shared->items, 1);   // the first managed word on this thread's stack
        ready = true;
        while (!go.load()) {
            std::this_thread::yield();
        }
        EXPECT_EQ(local[0], 7);
    });
    while (!ready.load()) {
        std::this_thread::yield();
    }
    off_frame([&] {
        shared = nullptr;                       // the thread's slice is the only holder now
    });
    settle_heap();
    EXPECT_EQ(Int::counter, 1u);
    go = true;
    t.join();
}

namespace {
    // An overload set of a text and of bytes, as the library's are: the
    // string's overload, the bytes' overload, and the exact match that a
    // literal and a std::string_view take (either converts to both)
    int pick(const string&) { return 1; }
    int pick(const slice<const byte>&) { return 2; }
    template<sgcl::detail::TextArgument T>
    int pick(const T&) { return 3; }

    // the same set without the exact match
    int pick_two(const string&) { return 1; }
    int pick_two(const slice<const byte>&) { return 2; }

    template<class A>
    constexpr bool resolves = requires(A a) { pick_two(a); };

    size_t size_of(const slice<const byte>& data) {
        return data.size();
    }
}

TEST(Slice_Tests, TextIsBytesWithItsOwner) {
    string s = "hello world";
    slice<const byte> b = s;                    // a string: its bytes, its owner
    EXPECT_EQ(b.size(), 11u);
    EXPECT_EQ(static_cast<const void*>(b.data()), static_cast<const void*>(s.data()));
    EXPECT_EQ(b.owner().get(), s.object());
    string_slice t = s.as_slice(6);
    slice<const byte> tb = t;                   // a text slice: the same, the owner carried over
    EXPECT_EQ(tb.size(), 5u);
    EXPECT_EQ(static_cast<const void*>(tb.data()), static_cast<const void*>(t.data()));
    EXPECT_EQ(tb.owner(), t.owner());
    sgcl::tracked_ptr block = make_tracked<Block>();
    slice<char> mutable_text(block, block->text, 3);
    slice<const byte> mb = mutable_text;
    EXPECT_EQ(mb.size(), 3u);
    EXPECT_EQ(mb.owner().get(), block.get());
    slice<const byte> empty = string();
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(size_of(s), 11u);                 // a parameter of bytes takes a text with its owner
    EXPECT_EQ(size_of(t), 5u);
}

// Text and bytes without an owner make no slice (DESIGN 682, 825): a literal,
// a character array, a C string, a std::string_view and a std::string are
// read through string_view and span, or copied into a string
TEST(Slice_Tests, TextWithoutAnOwnerMakesNoSlice) {
    static_assert(!makes<string_slice, const char (&)[3]>);
    static_assert(!makes<string_slice, char (&)[8]>);
    static_assert(!makes<string_slice, const char*>);
    static_assert(!makes<string_slice, char*>);
    static_assert(!makes<string_slice, std::string_view>);
    static_assert(!makes<string_slice, const std::string&>);
    static_assert(!makes<slice<const char16_t>, const char16_t (&)[5]>);
    static_assert(!makes<slice<char>, char (&)[8]>);
    static_assert(!makes<slice<const byte>, const char (&)[4]>);
    static_assert(!makes<slice<const byte>, std::string_view>);
    static_assert(!makes<slice<const byte>, const std::string&>);
    static_assert(!makes<slice<const byte>, const char*>);
    static_assert(!makes<slice<const byte>, const unsigned char (&)[4]>);
    static_assert(!makes<slice<const byte>, const std::array<uint8_t, 4>&>);
    static_assert(!makes<slice<const byte>, std::span<const byte>>);
    // the same characters copied into a string: a slice with its owner
    const string copied(std::string_view("ab"));
    string_slice s = copied;
    EXPECT_EQ(s.size(), 2u);
    EXPECT_TRUE(s == "ab");
    EXPECT_EQ(s.owner().get(), copied.object());
}

TEST(Slice_Tests, BytesTakeTextWithoutAmbiguity) {
    // what converts to bytes, and what does not: only what has an owner
    static_assert(std::is_convertible_v<const string&, slice<const byte>>);
    static_assert(std::is_convertible_v<const string_slice&, slice<const byte>>);
    static_assert(std::is_convertible_v<const slice<char>&, slice<const byte>>);
    static_assert(!std::is_convertible_v<std::string_view, slice<const byte>>);
    static_assert(!std::is_convertible_v<const char (&)[4], slice<const byte>>);
    static_assert(!std::is_convertible_v<char (&)[4], slice<const byte>>);
    static_assert(!std::is_convertible_v<const unsigned char (&)[4], slice<const byte>>);
    static_assert(!std::is_convertible_v<const std::array<uint8_t, 4>&, slice<const byte>>);
    static_assert(!std::is_convertible_v<const char*, slice<const byte>>);
    static_assert(!std::is_convertible_v<const std::string&, slice<const byte>>);
    static_assert(!std::is_convertible_v<const std::array<char, 4>&, slice<const byte>>);
    static_assert(!std::is_convertible_v<const slice<const byte>&, string_slice>);   // bytes are not text
    static_assert(!std::is_constructible_v<slice<byte>, const string&>);            // nor a buffer to write into
    static_assert(!std::is_constructible_v<slice<byte>, const char (&)[4]>);
    static_assert(!std::is_convertible_v<const slice<const wchar_t>&, slice<const byte>>);
    // a text and bytes in one overload set: a string picks the string's
    // overload; a text slice converts to both (a string made of a slice
    // implicitly), so it is ambiguous without an exact match of its own
    // (detail::TextArgument) and picks it with one; a literal and a
    // std::string convert to the string alone, since they make no slice; a
    // std::string_view converts to neither (the string's constructor from a
    // view is explicit, DESIGN 985) and is spelled string(v)
    static_assert(resolves<const string&>);
    static_assert(resolves<const slice<const byte>&>);
    static_assert(!resolves<const string_slice&>);
    static_assert(resolves<const std::string&>);
    static_assert(!resolves<const unsigned char (&)[4]>);
    static_assert(resolves<const char (&)[4]>);
    static_assert(!resolves<std::string_view>);
    static_assert(requires(std::string_view v) { pick_two(string(v)); });
    string s = "text";
    EXPECT_EQ(pick_two(s), 1);
    EXPECT_EQ(pick_two("text"), 1);
    EXPECT_EQ(pick_two(string(std::string_view("text"))), 1);
    EXPECT_EQ(pick_two(std::string("text")), 1);
    EXPECT_EQ(pick(s), 1);
    EXPECT_EQ(pick("text"), 3);
    char buffer[8] = "text";
    EXPECT_EQ(pick(buffer), 3);
    EXPECT_EQ(pick(std::string_view("text")), 3);
    EXPECT_EQ(pick(s.as_slice()), 3);           // a text slice: the exact match, its bytes
    EXPECT_EQ(pick(std::string("text")), 3);
    const char* c_string = "text";
    EXPECT_EQ(pick(c_string), 1);               // a C string: to the string, as before
}
