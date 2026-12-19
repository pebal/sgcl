//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail::SmallVector: the inline part and the block, the copy of what was
// written, the move in both states, and every byte let go of shown to the
// policy (a counting policy that stands for the wiping one: each wipe and
// each block given back is checked to cover exactly the elements dropped).
#include <tests/types.h>
#include <sgcl/core/detail/small_vector.h>

#include <cstdint>
#include <cstring>
#include <vector>

using sgcl::detail::SmallVector;

namespace {
    // What the vector let go of: bytes wiped in place, blocks given back
    // (each marked with 0xEE, so a read of freed or wiped bytes shows)
    struct Counting {
        static inline size_t wiped = 0;
        static inline size_t blocks_out = 0;
        static inline size_t blocks_back = 0;
        static inline size_t bytes_back = 0;

        static void reset() {
            wiped = blocks_out = blocks_back = bytes_back = 0;
        }

        static void* allocate(size_t bytes) {
            ++blocks_out;
            return ::operator new(bytes);
        }

        static void deallocate(void* p, size_t bytes) noexcept {
            std::memset(p, 0xEE, bytes);
            ++blocks_back;
            bytes_back += bytes;
            ::operator delete(p, bytes);
        }

        static void wipe(void* p, size_t bytes) noexcept {
            std::memset(p, 0xEE, bytes);
            wiped += bytes;
        }
    };

    using V = SmallVector<uint32_t, 4, Counting>;

    V filled(uint32_t n) {
        V v;
        for (uint32_t i = 0; i < n; ++i) {
            v.push_back(i * 10);
        }
        return v;
    }

    void expect_values(const V& v, uint32_t n) {
        ASSERT_EQ(v.size(), n);
        for (uint32_t i = 0; i < n; ++i) {
            EXPECT_EQ(v[i], i * 10);
        }
    }

    struct SmallVector_Tests : ::testing::Test {
        void SetUp() override {
            Counting::reset();
        }
    };
}

TEST_F(SmallVector_Tests, InlineThenOneBlock) {
    V v;
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), 4u);
    for (uint32_t i = 0; i < 4; ++i) {
        v.push_back(i * 10);
    }
    EXPECT_EQ(Counting::blocks_out, 0u);
    const uint32_t* inline_data = v.data();
    v.push_back(40);   // past the inline part: all of it moved to a block of 8
    EXPECT_EQ(Counting::blocks_out, 1u);
    EXPECT_EQ(v.capacity(), 8u);
    EXPECT_NE(v.data(), inline_data);
    EXPECT_EQ(Counting::wiped, 4 * sizeof(uint32_t));   // the inline elements the growth left
    for (uint32_t i = 5; i < 9; ++i) {
        v.push_back(i * 10);
    }
    EXPECT_EQ(v.capacity(), 16u);   // twice again
    EXPECT_EQ(Counting::blocks_back, 1u);
    EXPECT_EQ(Counting::bytes_back, 8 * sizeof(uint32_t));
    expect_values(v, 9);
    EXPECT_EQ(v.end() - v.begin(), 9);
}

TEST_F(SmallVector_Tests, PushBackOfItsOwnElementAcrossAGrowth) {
    V v = filled(4);
    v.push_back(v[1]);   // the argument lives in the inline part the growth wipes
    EXPECT_EQ(v[4], 10u);
}

TEST_F(SmallVector_Tests, CopyTakesOnlyWhatWasWritten) {
    V a = filled(3);
    V b(a);
    expect_values(b, 3);
    EXPECT_EQ(Counting::blocks_out, 0u);
    V big = filled(7);
    V c(big);   // a block of exactly 7
    expect_values(c, 7);
    EXPECT_EQ(c.capacity(), 7u);
    V d = filled(2);
    d = big;
    expect_values(d, 7);
    size_t wiped = Counting::wiped;
    d = a;   // into the block it has: the 4 dropped elements wiped
    expect_values(d, 3);
    EXPECT_EQ(Counting::wiped - wiped, 4 * sizeof(uint32_t));
    EXPECT_EQ(d.capacity(), 7u);
}

TEST_F(SmallVector_Tests, MoveOfInlineWipesTheSource) {
    V a = filled(3);
    Counting::reset();
    V b(std::move(a));
    expect_values(b, 3);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(Counting::wiped, 3 * sizeof(uint32_t));
    EXPECT_EQ(Counting::blocks_out, 0u);
}

TEST_F(SmallVector_Tests, MoveOfABlockTakesIt) {
    V a = filled(6);
    const uint32_t* block = a.data();
    V b(std::move(a));
    EXPECT_EQ(b.data(), block);
    EXPECT_TRUE(a.empty());
    EXPECT_EQ(a.capacity(), 4u);
    expect_values(b, 6);
    V c = filled(2);
    Counting::reset();
    c = std::move(b);   // its own two inline elements wiped first
    EXPECT_EQ(c.data(), block);
    EXPECT_EQ(Counting::wiped, 2 * sizeof(uint32_t));
    expect_values(c, 6);
    V d = filled(5);
    Counting::reset();
    d = std::move(c);   // its own block given back
    EXPECT_EQ(Counting::blocks_back, 1u);
    expect_values(d, 6);
}

TEST_F(SmallVector_Tests, ResizeZeroesGrowsExactlyAndWipesTheDropped) {
    V v(3);
    ASSERT_EQ(v.size(), 3u);
    for (auto x : v) {
        EXPECT_EQ(x, 0u);
    }
    v[0] = 7;
    v.resize(10);   // a block of exactly 10
    EXPECT_EQ(v.capacity(), 10u);
    EXPECT_EQ(v[0], 7u);
    for (size_t i = 1; i < 10; ++i) {
        EXPECT_EQ(v[i], 0u);
    }
    size_t wiped = Counting::wiped;
    v.resize(2);
    EXPECT_EQ(Counting::wiped - wiped, 8 * sizeof(uint32_t));
    EXPECT_EQ(v.capacity(), 10u);   // the room kept
    v.resize(5);
    EXPECT_EQ(v[2], 0u);   // grown back: zero, not what was there
    EXPECT_EQ(v[4], 0u);
    v.reserve(20);
    EXPECT_EQ(v.capacity(), 20u);
    EXPECT_EQ(v.size(), 5u);
}

TEST_F(SmallVector_Tests, ClearWipesAndKeepsTheBlock) {
    V v = filled(6);
    size_t cap = v.capacity();
    Counting::reset();
    v.clear();
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), cap);
    EXPECT_EQ(Counting::wiped, 6 * sizeof(uint32_t));
    EXPECT_EQ(Counting::blocks_back, 0u);
}

TEST_F(SmallVector_Tests, EraseFrontInBothStates) {
    V v = filled(4);
    v.erase_front(3);
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0], 30u);
    V w = filled(9);
    Counting::reset();
    w.erase_front(5);
    ASSERT_EQ(w.size(), 4u);
    for (uint32_t i = 0; i < 4; ++i) {
        EXPECT_EQ(w[i], (i + 5) * 10);
    }
    EXPECT_EQ(Counting::wiped, 5 * sizeof(uint32_t));   // the vacated end
    w.erase_front(4);
    EXPECT_TRUE(w.empty());
}

TEST_F(SmallVector_Tests, AppendGrowsToWhatIsNeeded) {
    V v = filled(2);
    uint32_t more[9] = {20, 30, 40, 50, 60, 70, 80, 90, 100};
    v.append(more, 9);
    EXPECT_EQ(v.capacity(), 11u);   // more than twice 4
    expect_values(v, 11);
    v.append(more, 0);
    EXPECT_EQ(v.size(), 11u);
}

// assign: into the room there is (the inline part, or a block it has),
// else a block of exactly n; of the old elements the ones past n wiped,
// the rest overwritten; an old block too small given back whole (the
// counting policy stands for the wiping one, which zeroes both)
TEST_F(SmallVector_Tests, AssignInPlaceOrAsABlockOfExactlyN) {
    uint32_t more[9] = {0, 10, 20, 30, 40, 50, 60, 70, 80};
    V v;
    // inline: fits, nothing out, nothing wiped
    v.assign(more, 3);
    expect_values(v, 3);
    EXPECT_EQ(v.capacity(), 4u);
    EXPECT_EQ(Counting::blocks_out, 0u);
    EXPECT_EQ(Counting::wiped, 0u);
    // fewer over the inline part: the one dropped wiped
    v.assign(more, 2);
    expect_values(v, 2);
    EXPECT_EQ(Counting::wiped, 1 * sizeof(uint32_t));
    // past the inline part: a block of exactly n (5, not the doubling's 8), the inline elements wiped
    Counting::reset();
    v.assign(more, 5);
    expect_values(v, 5);
    EXPECT_EQ(v.capacity(), 5u);
    EXPECT_EQ(Counting::blocks_out, 1u);
    EXPECT_EQ(Counting::wiped, 2 * sizeof(uint32_t));
    // over an existing block, fewer: the block kept, the dropped elements wiped
    Counting::reset();
    v.assign(more, 3);
    expect_values(v, 3);
    EXPECT_EQ(v.capacity(), 5u);
    EXPECT_EQ(Counting::blocks_out, 0u);
    EXPECT_EQ(Counting::wiped, 2 * sizeof(uint32_t));
    // over an existing block, more than it holds: a block of exactly n, the old one back whole
    Counting::reset();
    v.assign(more, 9);
    expect_values(v, 9);
    EXPECT_EQ(v.capacity(), 9u);
    EXPECT_EQ(Counting::blocks_out, 1u);
    EXPECT_EQ(Counting::blocks_back, 1u);
    EXPECT_EQ(Counting::bytes_back, 5 * sizeof(uint32_t));
    EXPECT_EQ(Counting::wiped, 0u);
    // nothing: empty, every element wiped, the block kept
    Counting::reset();
    v.assign(more, 0);
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.capacity(), 9u);
    EXPECT_EQ(Counting::wiped, 9 * sizeof(uint32_t));
    EXPECT_EQ(Counting::blocks_back, 0u);
    // a count past the bytes of a size_t: refused before any block is asked for, the vector as it was
    v.assign(more, 4);
    Counting::reset();
    EXPECT_THROW(v.assign(more, SIZE_MAX / sizeof(uint32_t) + 2), sgcl::length_error);
    EXPECT_EQ(Counting::blocks_out, 0u);
    EXPECT_EQ(v.capacity(), 9u);
    expect_values(v, 4);
}

TEST_F(SmallVector_Tests, DestructorLetsGoOfEverything) {
    {
        V v = filled(3);
        Counting::reset();
    }
    EXPECT_EQ(Counting::wiped, 3 * sizeof(uint32_t));
    {
        V v = filled(12);
        Counting::reset();
    }
    EXPECT_EQ(Counting::blocks_back, 1u);
    EXPECT_EQ(Counting::bytes_back, 16 * sizeof(uint32_t));
}

TEST_F(SmallVector_Tests, AgainstStdVector) {
    // a fixed sequence of every operation, checked after each step
    V v;
    std::vector<uint32_t> model;
    uint32_t x = 1;
    auto check = [&] {
        ASSERT_EQ(v.size(), model.size());
        for (size_t i = 0; i < model.size(); ++i) {
            ASSERT_EQ(v[i], model[i]);
        }
    };
    for (int round = 0; round < 200; ++round) {
        x = x * 1103515245u + 12345u;
        switch ((x >> 16) % 7) {
        case 0:
        case 1:
            v.push_back(x);
            model.push_back(x);
            break;
        case 2: {
            size_t n = (x >> 8) % 12;
            v.resize(n);
            model.resize(n);
            break;
        }
        case 3: {
            size_t n = model.empty() ? 0 : (x >> 8) % (model.size() + 1);
            v.erase_front(n);
            model.erase(model.begin(), model.begin() + n);
            break;
        }
        case 4: {
            V copy(v);
            v = std::move(copy);
            break;
        }
        case 5: {
            uint32_t more[3] = {x, x + 1, x + 2};
            v.append(more, 3);
            model.insert(model.end(), more, more + 3);
            break;
        }
        case 6: {
            uint32_t more[11];
            size_t n = (x >> 8) % 11;
            for (size_t k = 0; k < n; ++k) {
                more[k] = x + uint32_t(k);
            }
            v.assign(more, n);
            model.assign(more, more + n);
            break;
        }
        }
        check();
    }
}

// A count whose bytes pass SIZE_MAX (audit core-cont 6): refused with
// length_error before any block is asked for, the vector left as it was.
// Before, the bytes wrapped ((SIZE_MAX / 4 + 2) elements of 4 bytes asked
// for 4 bytes), the small block was taken and the capacity said 2^62 + 1;
// nothing was written past it in these two cases, so the old code fails
// here without a memory error
TEST_F(SmallVector_Tests, ACountPastTheBytesOfASizeT) {
    const size_t past = SIZE_MAX / sizeof(uint32_t) + 2;
    uint32_t more[4] = {30, 40, 50, 60};
    {
        V v;
        EXPECT_THROW(v.reserve(past), sgcl::length_error);
        EXPECT_EQ(v.capacity(), 4u);
        EXPECT_TRUE(v.empty());
    }
    {
        V v;
        EXPECT_THROW(v.append(more, past), sgcl::length_error);
        EXPECT_EQ(v.capacity(), 4u);
        EXPECT_TRUE(v.empty());
    }
    EXPECT_EQ(Counting::blocks_out, 0u);
}

// The same where the old code wrote past the block (a crash, or ASan's
// report, on the old code): resize past the bytes of a size_t, and an
// append whose sum with the size wraps
TEST_F(SmallVector_Tests, ACountPastTheBytesKeepsTheElements) {
    V v = filled(3);
    Counting::reset();
    EXPECT_THROW(v.resize(SIZE_MAX / sizeof(uint32_t) + 2), sgcl::length_error);
    uint32_t more[4] = {30, 40, 50, 60};
    EXPECT_THROW(v.append(more, SIZE_MAX - 1), sgcl::length_error);
    EXPECT_THROW(v.append(more, SIZE_MAX / sizeof(uint32_t) - 2), sgcl::length_error);   // one past the room the size leaves
    EXPECT_EQ(Counting::blocks_out, 0u);
    EXPECT_EQ(v.capacity(), 4u);
    expect_values(v, 3);
    v.append(more, 1);
    expect_values(v, 4);
}
