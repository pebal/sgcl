//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The two helpers of the connections' buffers (DESIGN 561 (2); sgcl/core/
// detail/connection_buffer.h and ingress_string.h), used by net's servers
// and links: clear_buffer, a buffer emptied at a message's end with its room
// past a bound given back; IngressString, a message of a declared size made
// in its own string as its bytes come. Here because only net uses them; the
// sizes expected follow from the rules the headers state (IngressReserve:
// min(declared, arrived + 64 KiB) at first, then doubling, never past the
// declared size).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/ingress_string.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    namespace cd = sgcl::detail;
}

// --- clear_buffer --------------------------------------------------------------------------------

TEST(ConnectionBuffers, ClearBufferOfAnEmptyBufferLeavesItEmpty) {
    std::string s;
    cd::clear_buffer(s);
    EXPECT_TRUE(s.empty());
    std::vector<uint8_t> v;
    cd::clear_buffer(v);
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), 0u);
}

TEST(ConnectionBuffers, ClearBufferKeepsTheRoomUpToTheBound) {
    std::string s(cd::BufferKeep, 'x');   // capacity at least BufferKeep; exactly what reserve gave
    s.shrink_to_fit();
    const size_t room = s.capacity();
    if (room > cd::BufferKeep) {
        GTEST_SKIP() << "the library's string rounds " << cd::BufferKeep << " up to " << room;
    }
    cd::clear_buffer(s);
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s.capacity(), room) << "a buffer within the bound keeps its room: the next message costs no allocation";
    std::vector<uint8_t> v(1000);
    const size_t vroom = v.capacity();
    cd::clear_buffer(v);
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), vroom);
}

TEST(ConnectionBuffers, ClearBufferGivesBackTheRoomPastTheBound) {
    std::string s(cd::BufferKeep + 1, 'x');
    cd::clear_buffer(s);
    EXPECT_TRUE(s.empty());
    EXPECT_LE(s.capacity(), std::string().capacity()) << "back to what a new string is";
    std::vector<uint8_t> v(size_t(2) << 20);
    cd::clear_buffer(v);
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), 0u);
}

TEST(ConnectionBuffers, ClearBufferTakesItsOwnBound) {
    std::string s(size_t(512) << 10, 'x');
    cd::clear_buffer(s, size_t(1) << 20);   // 512 KiB under a bound of 1 MiB: kept
    EXPECT_TRUE(s.empty());
    EXPECT_GE(s.capacity(), size_t(512) << 10);
    cd::clear_buffer(s, 0);   // a bound of 0: any room given back
    EXPECT_LE(s.capacity(), std::string().capacity());
}

// --- IngressString --------------------------------------------------------------------------------

TEST(ConnectionBuffers, IngressStringIsEmptyBeforeAMessage) {
    cd::IngressString b;
    EXPECT_EQ(b.size(), 0u);
    EXPECT_EQ(b.capacity(), 0u);
    EXPECT_EQ(b.missing(), 0u);
    EXPECT_TRUE(b.finish().empty());
    b.reset();
    EXPECT_EQ(b.capacity(), 0u);
}

TEST(ConnectionBuffers, IngressStringOfASmallMessageTakesItsSizeAtOnce) {
    // declared 100, nothing here yet: min(100, 0 + 64 KiB) = 100
    cd::IngressString b;
    b.begin(100, 0);
    EXPECT_EQ(b.capacity(), 100u);
    EXPECT_EQ(b.missing(), 100u);
    const std::string text(100, 'a');
    b.append(text.data(), 40);
    b.append(text.data() + 40, 60);
    EXPECT_EQ(b.missing(), 0u);
    EXPECT_EQ(b.capacity(), 100u) << "no growth: the room was the size";
    string s = b.finish();
    EXPECT_EQ(s.as_string_view(), text);
    EXPECT_EQ(b.capacity(), 0u) << "nothing kept after the message";
    EXPECT_EQ(b.size(), 0u);
}

TEST(ConnectionBuffers, IngressStringOfADeclaredSizeOfZeroIsEmpty) {
    cd::IngressString b;
    b.begin(0, 0);
    EXPECT_EQ(b.capacity(), 0u);
    EXPECT_EQ(b.missing(), 0u);
    const char x = 'x';
    b.append(&x, 1);   // past the declared size: not taken
    EXPECT_EQ(b.size(), 0u);
    EXPECT_TRUE(b.finish().empty());
}

TEST(ConnectionBuffers, IngressStringTrustsADeclaredSizeOnlyAsFarAsTheBytesThatCame) {
    // a peer declares 1 GiB and sends 10 bytes: 64 KiB and 10 asked
    // (IngressReserve), which reach 74 bytes into a second page with the
    // headers: cut to the one page (its room the page less 64 bytes)
    cd::IngressString b;
    b.begin(size_t(1) << 30, 10);
    EXPECT_EQ(b.capacity(), config::page_size - 64);
    b.append("0123456789", 10);
    EXPECT_EQ(b.size(), 10u);
    EXPECT_EQ(b.missing(), (size_t(1) << 30) - 10);
    b.reset();
    EXPECT_EQ(b.capacity(), 0u);
    EXPECT_EQ(b.size(), 0u);
}

TEST(ConnectionBuffers, IngressStringGrowsByDoublingNeverPastTheDeclaredSize) {
    // declared 300 000, 1 000 here at first: IngressReserve asks 66 536,
    // a few bytes into a second page, cut to one page (65 472, the page
    // less 64 bytes of headers); then 131 008 asked (twice 65 472 is under
    // the 64 KiB step), two whole pages; then 262 016 asked, four pages,
    // with the declared size within the fifth: 300 000 at once. The bytes
    // kept across every growth
    const size_t declared = 300000;
    std::string text(declared, '\0');
    for (size_t i = 0; i < declared; ++i) {
        text[i] = char('a' + i % 23);
    }
    cd::IngressString b;
    b.begin(declared, 1000);
    std::vector<size_t> rooms{b.capacity()};
    for (size_t at = 0; at < declared; at += 4096) {
        const size_t n = std::min<size_t>(4096, declared - at);
        b.append(text.data() + at, n);
        if (b.capacity() != rooms.back()) {
            rooms.push_back(b.capacity());
        }
    }
    EXPECT_EQ(rooms, (std::vector<size_t>{65472, 131008, 300000}));
    EXPECT_EQ(b.missing(), 0u);
    string s = b.finish();
    EXPECT_EQ(s.as_string_view(), text);
}

TEST(ConnectionBuffers, IngressStringAppendStopsAtTheDeclaredSize) {
    cd::IngressString b;
    b.begin(5, 0);
    b.append("abcdefgh", 8);
    EXPECT_EQ(b.size(), 5u);
    EXPECT_EQ(b.finish().as_string_view(), "abcde");
}

TEST(ConnectionBuffers, IngressStringFinishedEarlyGivesWhatCame) {
    cd::IngressString b;
    b.begin(1000, 0);
    b.append("abc", 3);
    EXPECT_EQ(b.finish().as_string_view(), "abc");   // a short string: made in an object of its own size
    EXPECT_EQ(b.capacity(), 0u);
}

TEST(ConnectionBuffers, IngressStringCanBeBegunAgain) {
    cd::IngressString b;
    b.begin(3, 0);
    b.append("xyz", 3);
    b.begin(2, 2);   // the message before dropped
    b.append("pq", 2);
    EXPECT_EQ(b.finish().as_string_view(), "pq");
}

// The rooms a message of n bytes goes through add up to under 2n plus the
// first room's slack: what the managed heap is asked for, per byte. Debug
// only (managed memory is counted there). Bound: 2 bytes a byte (the
// doubling's sum) and an eighth for the string's size classes, as the
// readers of DESIGN 560 are held to. Pages of 64 KiB: at n = 8 (128 KiB)
// one page and the declared size (3 pages), at n = 32 one, two, four
// pages and the declared size (9): 2 bytes a byte between them. Without
// the rooms fitted to whole pages each room took a page more for its
// headers (2.33)
TEST(ConnectionBuffers, IngressStringAllocatesUnderTwiceItsSize) {
    auto gen = [](size_t n) {
        return std::string(n * 16384, 'm');
    };
    auto f = [](const std::string& text) {
        cd::IngressString b;
        b.begin(text.size(), 0);
        for (size_t at = 0; at < text.size(); at += 16384) {
            b.append(text.data() + at, 16384);
        }
        return b.finish().size();
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 8, .peak_per_unit = 16384 * 9 / 4, .allocated_per_unit = 16384 * 9 / 4});
}
