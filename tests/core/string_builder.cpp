//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail::StringBuilder (DESIGN 893): text of unknown length built straight
// into a string's object. The expected texts are a std::string model built
// alongside (the characters), RFC 3629's encodings written out by hand (the
// code points) and txt::format's {} (the numbers: what the header promises
// to write); the slack of a finished string is checked against the size of
// its managed object, read from its page as string_data.h's poisoning
// reads it.
#include <src/core/detail/string_builder.h>
#include <sgcl/txt/format.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using sgcl::detail::StringBuilder;

namespace {
    // The bytes of the managed object a string's characters lie in (its
    // header, characters, terminator and slack): a class's object size, or
    // a buffer's capacity
    size_t object_bytes(const string& s) {
        const void* p = s.data() - sizeof(sgcl::detail::StringHeader);
        auto& m = sgcl::detail::Page::metadata_of(p);
#if defined(SGCL_ASAN)
        const size_t slot = m.user_size;   // the slot past its redzone
#else
        const size_t slot = m.object_size;
#endif
        return m.is_array ? (static_cast<const sgcl::detail::ArrayBase*>(p) - 1)->capacity : slot;
    }

    // The room of a string's object: its characters past the header and the terminator
    size_t object_room(const string& s) {
        return object_bytes(s) - sizeof(sgcl::detail::StringHeader) - 1;
    }

    // The slack the header promises: the room at most twice the string,
    // or the object a string of these characters made directly has
    void expect_slack_as_promised(const string& s) {
        if (s.empty()) {
            return;
        }
        string direct(std::string_view(s.data(), s.size()));
        EXPECT_TRUE(object_room(s) <= 2 * s.size() || object_bytes(s) == object_bytes(direct))
            << "size " << s.size() << " room " << object_room(s) << " direct " << object_room(direct);
    }

    char pattern(size_t i) {
        return char(i % 7 == 6 ? 0xC4 + i % 3 : 'a' + (i * 7) % 26);
    }

    // A builder of n characters, one at a time, and its model
    string built_by_chars(size_t n, std::string& model) {
        StringBuilder b;
        model.clear();
        for (size_t i = 0; i < n; ++i) {
            b.append(pattern(i));
            model.push_back(pattern(i));
        }
        EXPECT_EQ(b.size(), n);
        EXPECT_EQ(b.view(), model);
        return b.finish();
    }
}

// A builder that never had anything: no room, the empty string, again and again
TEST(StringBuilder_Tests, AnEmptyBuilderFinishesTheEmptyString) {
    StringBuilder b;
    EXPECT_TRUE(b.empty());
    EXPECT_EQ(b.size(), 0u);
    EXPECT_EQ(b.capacity(), 0u);
    EXPECT_TRUE(b.view().empty());
    EXPECT_TRUE(b.finish().empty());
    EXPECT_TRUE(b.finish().empty());
    b.append(std::string_view());
    b.append("");
    b.append(static_cast<const char*>(nullptr));
    EXPECT_EQ(b.capacity(), 0u);   // no characters asked for no room
    EXPECT_TRUE(b.finish().empty());
}

TEST(StringBuilder_Tests, OneCharacter) {
    StringBuilder b;
    b.append('x');
    EXPECT_EQ(b.size(), 1u);
    EXPECT_EQ(b.capacity(), 23u);   // the first room: a slot of 32 bytes
    string s = b.finish();
    EXPECT_EQ(s, "x");
    EXPECT_EQ(s.size(), 1u);
    EXPECT_EQ(s.c_str()[1], '\0');
    EXPECT_EQ(object_bytes(s), 12u);   // copied into its exact class: header, 'x', terminator
    EXPECT_TRUE(b.empty());
    EXPECT_EQ(b.capacity(), 23u);   // the room kept for the next text
}

// Every length up to 300 (each size class of 4 bytes), the classes past it
// at their edges, the last class, a page, 64 KiB and past it (a buffer of
// its own): one character at a time, the string the model's, its terminator
// in place, its slack as the header promises
TEST(StringBuilder_Tests, GrowthPastEverySizeClass) {
    std::vector<size_t> lengths;
    for (size_t n = 1; n <= 300; ++n) {
        lengths.push_back(n);
    }
    for (size_t i = 0; i < sgcl::detail::StringLargeClasses; ++i) {
        const size_t room = sgcl::detail::string_large_class(i) - 9;
        lengths.insert(lengths.end(), {room - 1, room, room + 1});
    }
    for (size_t n : {size_t(49951), size_t(49952), size_t(49953), size_t(65535), size_t(65536), size_t(65537),
                     size_t(131072), size_t(1) << 20, (size_t(1) << 20) + 1}) {
        lengths.push_back(n);
    }
    std::string model;
    for (size_t n : lengths) {
        string s = built_by_chars(n, model);
        ASSERT_EQ(s.size(), n);
        ASSERT_EQ(std::string_view(s), model) << n;
        ASSERT_EQ(s.c_str()[n], '\0');
        expect_slack_as_promised(s);
    }
}

// The same by pieces of every length 1..40, across every growth
TEST(StringBuilder_Tests, GrowthByPieces) {
    std::string text;
    for (size_t i = 0; i < 300000; ++i) {
        text.push_back(pattern(i * 3));
    }
    for (size_t piece = 1; piece <= 40; ++piece) {
        StringBuilder b;
        std::string model;
        for (size_t at = 0; at + piece <= text.size() && model.size() < 70000 + piece * 997; at += piece) {
            b.append(std::string_view(text).substr(at, piece));
            model.append(text, at, piece);
        }
        string s = b.finish();
        ASSERT_EQ(std::string_view(s), model) << piece;
        expect_slack_as_promised(s);
    }
}

// reserve(n): room for n at once, all of it used with no growth (the
// characters never move); a reserve below what is held changes nothing;
// one below the need grows past it as without it
TEST(StringBuilder_Tests, ReserveExactAndBelowTheNeed) {
    for (size_t n : {size_t(1), size_t(23), size_t(24), size_t(247), size_t(248), size_t(5000), size_t(49952),
                     size_t(65536), size_t(300000)}) {
        StringBuilder b;
        b.reserve(n);
        ASSERT_GE(b.capacity(), n);
        const size_t room = b.capacity();
        b.append('a');
        const char* at = b.view().data();
        std::string model = "a";
        for (size_t i = 1; i < room; ++i) {
            b.append(pattern(i));
            model.push_back(pattern(i));
        }
        EXPECT_EQ(b.capacity(), room) << n;   // no growth up to the room reserved
        EXPECT_EQ(b.view().data(), at) << n;
        b.reserve(n / 2);
        EXPECT_EQ(b.capacity(), room);
        b.reserve(0);
        EXPECT_EQ(b.capacity(), room);
        string s = b.finish();
        EXPECT_EQ(std::string_view(s), model);
        EXPECT_EQ(object_room(s), room);   // the room is the string's object: filled, no copy
    }
    StringBuilder b;
    b.reserve(10);
    std::string model;
    for (size_t i = 0; i < 1000; ++i) {
        b.append(pattern(i));
        model.push_back(pattern(i));
    }
    EXPECT_EQ(std::string_view(b.finish()), model);
    // A reserve after some text keeps it
    StringBuilder c;
    c.append("abc");
    c.reserve(10000);
    EXPECT_GE(c.capacity(), 10000u);
    EXPECT_EQ(c.view(), "abc");
    // A reserve of far more than the text: the string a copy of its exact class, the room kept
    string small = c.finish();
    EXPECT_EQ(small, "abc");
    EXPECT_EQ(object_bytes(small), 12u);
    EXPECT_GE(c.capacity(), 10000u);
}

// A piece of the builder's own text appended, at a growth and without one
TEST(StringBuilder_Tests, AppendOfItsOwnText) {
    StringBuilder b;
    b.append("abc");
    std::string model = "abc";
    for (int k = 0; k < 18; ++k) {   // doubled each round: past 64 KiB, every growth a self-append
        b.append(b.view());
        model += model;
        ASSERT_EQ(b.view(), model) << k;
    }
    // a piece from the middle, at the exact point of a growth and within the room
    StringBuilder c;
    for (size_t i = 0; i < 23; ++i) {
        c.append(pattern(i));
    }
    ASSERT_EQ(c.size(), c.capacity());
    std::string m(c.view());
    c.append(c.view().substr(5, 10));   // needs a growth: copied before the room goes
    m += m.substr(5, 10);
    EXPECT_EQ(c.view(), m);
    c.append(c.view().substr(0, 3));   // within the room
    m += m.substr(0, 3);
    EXPECT_EQ(c.view(), m);
    EXPECT_EQ(std::string_view(c.finish()), m);
}

TEST(StringBuilder_Tests, ClearKeepsTheRoom) {
    StringBuilder b;
    for (int i = 0; i < 100; ++i) {
        b.append('q');
    }
    const size_t room = b.capacity();
    const char* at = b.view().data();
    b.clear();
    EXPECT_TRUE(b.empty());
    EXPECT_EQ(b.capacity(), room);
    b.append("again");
    EXPECT_EQ(b.view(), "again");
    EXPECT_EQ(b.view().data(), at);
    EXPECT_EQ(b.finish(), "again");
}

// finish() twice: the second the empty string; a builder used again after
// a finish that handed its room over makes a new one
TEST(StringBuilder_Tests, FinishTwiceAndAgain) {
    StringBuilder b;
    for (int i = 0; i < 20; ++i) {
        b.append(char('a' + i));
    }
    string first = b.finish();   // 20 of 23: the room is the string
    EXPECT_EQ(first, "abcdefghijklmnopqrst");
    EXPECT_EQ(b.capacity(), 0u);
    EXPECT_TRUE(b.finish().empty());
    b.append("next");
    EXPECT_EQ(b.finish(), "next");
    EXPECT_EQ(first, "abcdefghijklmnopqrst");   // the first string is its own
}

TEST(StringBuilder_Tests, DefaultConstructedAndMovedFrom) {
    StringBuilder a;
    a.append("text of a builder");
    StringBuilder b(std::move(a));
    EXPECT_TRUE(a.empty());   // NOLINT(bugprone-use-after-move): the moved-from state is defined
    EXPECT_EQ(a.capacity(), 0u);
    EXPECT_TRUE(a.view().empty());
    EXPECT_TRUE(a.finish().empty());
    a.append("reused");
    EXPECT_EQ(a.view(), "reused");
    EXPECT_EQ(b.view(), "text of a builder");
    StringBuilder c;
    c.append("dropped");
    c = std::move(b);
    EXPECT_EQ(c.view(), "text of a builder");
    EXPECT_TRUE(b.empty());   // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(b.capacity(), 0u);
    c = std::move(c);   // to itself: nothing changes
    EXPECT_EQ(c.view(), "text of a builder");
    EXPECT_EQ(c.finish(), "text of a builder");
    static_assert(!std::is_copy_constructible_v<StringBuilder> && !std::is_copy_assignable_v<StringBuilder>);
    static_assert(std::is_nothrow_move_constructible_v<StringBuilder> && std::is_nothrow_move_assignable_v<StringBuilder>);
}

// A code point of every UTF-8 length, at the edges of each (RFC 3629,
// section 3), and the values that are no scalar value: U+FFFD
TEST(StringBuilder_Tests, CodePointsAsUtf8) {
    struct Case {
        char32_t c;
        std::string_view bytes;
    };
    const Case cases[] = {
        {U'\0', std::string_view("\0", 1)},
        {0x41, "A"},
        {0x7F, "\x7F"},
        {0x80, "\xC2\x80"},
        {0xE9, "\xC3\xA9"},
        {0x7FF, "\xDF\xBF"},
        {0x800, "\xE0\xA0\x80"},
        {0x20AC, "\xE2\x82\xAC"},
        {0xD7FF, "\xED\x9F\xBF"},
        {0xE000, "\xEE\x80\x80"},
        {0xFFFD, "\xEF\xBF\xBD"},
        {0xFFFF, "\xEF\xBF\xBF"},
        {0x10000, "\xF0\x90\x80\x80"},
        {0x1F600, "\xF0\x9F\x98\x80"},
        {0x10FFFF, "\xF4\x8F\xBF\xBF"},
        {0xD800, "\xEF\xBF\xBD"},       // a surrogate: no scalar value
        {0xDFFF, "\xEF\xBF\xBD"},
        {0x110000, "\xEF\xBF\xBD"},     // past the last code point
        {0xFFFFFFFF, "\xEF\xBF\xBD"},
    };
    std::string model;
    StringBuilder all;
    for (auto& k : cases) {
        StringBuilder b;
        b.append(k.c);
        EXPECT_EQ(b.view(), k.bytes) << uint32_t(k.c);
        all.append(k.c);
        model += k.bytes;
    }
    EXPECT_EQ(std::string_view(all.finish()), model);
    // at the edge of the room: a four-byte code point into a room with fewer left
    StringBuilder edge;
    for (int i = 0; i < 21; ++i) {
        edge.append('x');
    }
    edge.append(char32_t(0x1F600));
    EXPECT_EQ(edge.view(), std::string(21, 'x') + "\xF0\x9F\x98\x80");
}

// Every number type at its edges against format's {} (what the header
// promises), one after another and at the edge of a room
namespace {
    template<class T>
    void expect_integers_as_format() {
        using L = std::numeric_limits<T>;
        const T values[] = {T(0), T(1), T(9), T(10), L::max(), T(L::max() - 1), L::min(), T(L::min() + 1), T(42), T(100)};
        StringBuilder all;
        std::string model;
        for (T v : values) {
            StringBuilder b;
            b.append(v);
            string expected = txt::format("{}", v);
            EXPECT_EQ(b.view(), std::string_view(expected));
            all.append(v);
            model += std::string_view(expected);
        }
        if constexpr (std::is_signed_v<T>) {
            StringBuilder b;
            b.append(T(-1));
            EXPECT_EQ(b.view(), std::string_view(txt::format("{}", T(-1))));
        }
        EXPECT_EQ(std::string_view(all.finish()), model);
    }

    template<class F>
    void expect_floating_as_format() {
        using L = std::numeric_limits<F>;
        const F values[] = {F(0), -F(0), F(1), F(-1), F(1.5), F(0.1), F(1) / F(3), F(100), F(100000), F(1e21), F(1e-7),
                            F(123456789), L::max(), L::lowest(), L::min(), L::denorm_min(), L::epsilon(),
                            L::infinity(), -L::infinity(), L::quiet_NaN(), F(2.5e-30)};
        StringBuilder all;
        std::string model;
        for (F v : values) {
            StringBuilder b;
            b.append(v);
            string expected = txt::format("{}", v);
            EXPECT_EQ(b.view(), std::string_view(expected)) << double(v);
            all.append(v);
            model += std::string_view(expected);
        }
        EXPECT_EQ(std::string_view(all.finish()), model);
    }
}

TEST(StringBuilder_Tests, NumbersAsFormatWritesThem) {
    expect_integers_as_format<signed char>();
    expect_integers_as_format<unsigned char>();
    expect_integers_as_format<short>();
    expect_integers_as_format<unsigned short>();
    expect_integers_as_format<int>();
    expect_integers_as_format<unsigned>();
    expect_integers_as_format<long>();
    expect_integers_as_format<unsigned long>();
    expect_integers_as_format<long long>();
    expect_integers_as_format<unsigned long long>();
    expect_floating_as_format<float>();
    expect_floating_as_format<double>();
    // a long double in its shortest form, read back (format names it as a double where the two are one)
    StringBuilder b;
    b.append(0.1L);
    EXPECT_EQ(std::strtold(std::string(b.view()).c_str(), nullptr), 0.1L);
    // a number at the edge of a room: the room grows first
    StringBuilder edge;
    for (int i = 0; i < 20; ++i) {
        edge.append('x');
    }
    edge.append(std::numeric_limits<int64_t>::min());
    edge.append(-std::numeric_limits<double>::denorm_min());
    EXPECT_EQ(edge.view(), std::string(20, 'x') + "-9223372036854775808" + "-5e-324");
}

namespace {
    template<class T>
    concept Appends = requires(StringBuilder& s, T v) { s.append(v); };
}

// A literal is read up to its first NUL or its end; a span of its own
// overload; nothing else converts to a number or a character
TEST(StringBuilder_Tests, TheFormsOfText) {
    StringBuilder b;
    const char full[3] = {'a', 'b', 'c'};   // no NUL: read to its end, never past it
    b.append(full);
    const char cut[6] = {'d', 'e', '\0', 'x', 'y', '\0'};
    b.append(cut);
    char buffer[] = "fg";
    b.append(buffer);
    b.append(static_cast<char*>(buffer));
    b.append(std::string("hi"));
    b.append(string("jk"));
    b.append(string("_lm_").substr(1, 2));
    const char bytes[] = {'n', 'o'};
    b.append(span<const char>(bytes, 2));
    b.append(span<char>(buffer, 1));
    EXPECT_EQ(b.view(), "abcdefgfghijklmnof");
    static_assert(Appends<int> && Appends<unsigned> && Appends<char> && Appends<char32_t> && Appends<double> && Appends<float>
                  && Appends<long double> && Appends<int64_t> && Appends<uint8_t> && Appends<const char*> && Appends<std::string>);
    static_assert(!Appends<bool> && !Appends<std::nullptr_t> && !Appends<char16_t> && !Appends<wchar_t> && !Appends<char8_t>
                  && !Appends<const char16_t*> && !Appends<void*>);
}

// Past what a string holds (4 G - 1 characters): length_error before any
// byte is read or any room taken, the text built before it kept
TEST(StringBuilder_Tests, PastWhatAStringHolds) {
    StringBuilder b;
    b.append("kept");
    EXPECT_THROW(b.reserve(size_t(UINT32_MAX) + 1), std::length_error);
    const char one = 'z';
    EXPECT_THROW(b.append(std::string_view(&one, size_t(UINT32_MAX))), std::length_error);   // 4 + 4 G - 1: never read
    EXPECT_EQ(b.view(), "kept");
    EXPECT_EQ(b.finish(), "kept");
}

// The room is a root by its state: a builder on a stack, in a managed
// object and in a std container keeps its text across full collections
TEST(StringBuilder_Tests, TheRoomOutlivesCollections) {
    struct Holder {
        StringBuilder b;
    };
    StringBuilder local;
    auto held = tracked_ptr<Holder>(make_tracked<Holder>());
    std::vector<StringBuilder> outside(2);
    std::string model;
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 3000; ++i) {
            local.append(pattern(i));
            held->b.append(pattern(i));
            outside[1].append(pattern(i));
            model.push_back(pattern(i));
        }
        collector::force_collect(true);
    }
    EXPECT_EQ(std::string_view(local.finish()), model);
    EXPECT_EQ(std::string_view(held->b.finish()), model);
    EXPECT_EQ(std::string_view(outside[1].finish()), model);
}

// Memory per character (Debug: managed memory is counted there only): the
// rooms a build of n characters goes through add up to less than twice the
// last, and the last is less than three times n (twice the room before it,
// rounded up to its class, which is at most half again past 256 bytes, or
// to whole pages past the classes): B(n) < 6 n allocated, and the peak alike,
// since the old rooms wait for a sweep (their unique_ptr's delete destroys
// the object, the slot returns to its pool in the sweep). What one more
// character costs, (B(4n) - B(n)) / 3n, is then below (24 n - n) / 3n = 7.7:
// a bound of 8 for the peak and for the bytes allocated (measured at
// n = 50 000: 1.3 and 1.3, 256 472 and 453 080 bytes in 12 rooms)
TEST(StringBuilder_Tests, MemoryPerCharacter) {
    auto gen = [](size_t n) { return n; };
    auto f = [](size_t n) {
        StringBuilder b;
        for (size_t i = 0; i < n; ++i) {
            b.append(char('a' + i % 26));
        }
        return b.finish();
    };
    // managed memory alone: the builder allocates nothing else (and tests_core
    // has an operator new of its own, string_alloc.cpp, which the meter does not count)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 50000, .peak_per_unit = 8, .allocated_per_unit = 8,
                                                           .which = memory_linearity::memory::managed});
}
