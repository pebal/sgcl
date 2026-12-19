//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/depth_guard.h (DESIGN 540, group d): the count of levels, the
// limit at its edge, the count given back on every path; depth_budget of
// the frame sizes; and a recursion of 1 KB frames that the input asks to go
// 100 000 levels deep, on a thread of a 512 KB stack (the stack of macOS's
// threads other than the main one), stopped at the budget with no crash.
#include <tests/types.h>
#include <src/core/detail/depth_guard.h>

#include <pthread.h>

#include <cstdint>
#include <cstring>

using sgcl::detail::depth_budget;
using sgcl::detail::DepthGuard;
using sgcl::detail::InputDepthBudget;

namespace {
    // Goes `left` levels deep (each with a frame of about 1 KB), under the
    // guard; the deepest level reached in `deepest`. False when the guard
    // stopped it.
    SGCL_NOINLINE bool descend(uint32_t& depth, uint32_t left, uint32_t& deepest, uint32_t limit = InputDepthBudget) {
        DepthGuard guard(depth, limit);
        if (!guard) {
            return false;
        }
        char frame[1000];
        std::memset(frame, int(left), sizeof frame);
        asm volatile("" : : "r"(frame) : "memory");   // the frame kept, its size counted
        deepest = depth > deepest ? depth : deepest;
        if (left == 0) {
            return true;
        }
        bool ok = descend(depth, left - 1, deepest, limit);
        return ok && frame[left % sizeof frame] == char(left);
    }

    struct DeepRun {
        uint32_t depth = 0;
        uint32_t deepest = 0;
        bool ok = true;
    };

    void* deep_run(void* arg) {
        auto* run = static_cast<DeepRun*>(arg);
        run->ok = descend(run->depth, 100000, run->deepest);
        return nullptr;
    }
}

TEST(DetailDepthGuard, CountsLevels) {
    uint32_t depth = 0;
    {
        DepthGuard a(depth, 2);
        EXPECT_TRUE(bool(a));
        EXPECT_EQ(depth, 1u);
        {
            DepthGuard b(depth, 2);
            EXPECT_TRUE(bool(b));                 // the limit itself is allowed
            EXPECT_EQ(depth, 2u);
            {
                DepthGuard c(depth, 2);
                EXPECT_FALSE(bool(c));            // one past it
                EXPECT_EQ(depth, 3u);
            }
            EXPECT_EQ(depth, 2u);
        }
    }
    EXPECT_EQ(depth, 0u);                         // given back on every level
    {
        DepthGuard zero(depth, 0);
        EXPECT_FALSE(bool(zero));                 // a limit of 0 allows no level
    }
    EXPECT_EQ(depth, 0u);
    static_assert(noexcept(DepthGuard(depth)));
}

TEST(DetailDepthGuard, StopsAtTheBudget) {
    uint32_t depth = 0, deepest = 0;
    EXPECT_TRUE(descend(depth, InputDepthBudget - 1, deepest));   // budget levels exactly
    EXPECT_EQ(deepest, InputDepthBudget);
    EXPECT_EQ(depth, 0u);
    deepest = 0;
    EXPECT_FALSE(descend(depth, InputDepthBudget, deepest));      // one more
    EXPECT_EQ(deepest, InputDepthBudget);
    EXPECT_EQ(depth, 0u);                                         // given back on the error path
    deepest = 0;
    EXPECT_FALSE(descend(depth, 50, deepest, 10));                // a limit of the caller's
    EXPECT_EQ(deepest, 10u);
    EXPECT_EQ(depth, 0u);
}

TEST(DetailDepthGuard, Budgets) {
    static_assert(InputDepthBudget == 256);
    static_assert(depth_budget(1024) == 256);
    static_assert(depth_budget(2048) == 128);       // field_list's frames of about 2 KB
    static_assert(depth_budget(100) == 2621);
    static_assert(depth_budget(0) == 262144);       // a frame of nothing counted as a byte
    static_assert(depth_budget(1u << 30) == 1);     // at least one level
    static_assert(sgcl::detail::InputStackBytes == 512 * 1024);
}

// The input asks for 100 000 levels; the thread's stack is 512 KB: the
// guard stops it at 256 levels, about 260 KB of frames
TEST(DetailDepthGuard, SmallStack) {
    pthread_attr_t attr;
    ASSERT_EQ(pthread_attr_init(&attr), 0);
    ASSERT_EQ(pthread_attr_setstacksize(&attr, 512 * 1024), 0);
    DeepRun run;
    pthread_t thread;
    ASSERT_EQ(pthread_create(&thread, &attr, deep_run, &run), 0);
    ASSERT_EQ(pthread_join(thread, nullptr), 0);
    pthread_attr_destroy(&attr);
    EXPECT_FALSE(run.ok);
    EXPECT_EQ(run.deepest, InputDepthBudget);
    EXPECT_EQ(run.depth, 0u);
}
