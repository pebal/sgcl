//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/work_budget.h (DESIGN 540, groups c and l): a budget of n allows n
// steps exactly, a spend past it fails and every spend after fails too;
// for_input proportional to the input, with its floor and its saturation;
// an exponential walk stopped by the budget in a time linear in the input.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <sgcl/core/detail/work_budget.h>

#include <cstdint>

using sgcl::detail::WorkBudget;

namespace {
    // 2^n paths, the walk of a DAG without memoization (the audit's c3):
    // false once the budget is gone
    bool walk(uint32_t n, WorkBudget& budget) {
        if (!budget.spend()) {
            return false;
        }
        if (n == 0) {
            return true;
        }
        return walk(n - 1, budget) && walk(n - 1, budget);
    }
}

TEST(DetailWorkBudget, ExactSteps) {
    WorkBudget b(3);
    EXPECT_EQ(b.left(), 3u);
    EXPECT_TRUE(b.spend());
    EXPECT_TRUE(b.spend(2));
    EXPECT_EQ(b.left(), 0u);
    EXPECT_FALSE(b.exhausted());                  // spent to the last step, not past it
    EXPECT_TRUE(b.spend(0));
    EXPECT_FALSE(b.spend());                      // one past
    EXPECT_TRUE(b.exhausted());
    EXPECT_FALSE(b.spend(0));                     // stays spent
    EXPECT_FALSE(b.spend());

    WorkBudget big(10);
    EXPECT_FALSE(big.spend(11));                  // a batch past the budget
    EXPECT_TRUE(big.exhausted());
    EXPECT_EQ(big.left(), 0u);

    WorkBudget none(0);
    EXPECT_TRUE(none.spend(0));
    EXPECT_FALSE(none.spend());

    WorkBudget all(UINT64_MAX);
    EXPECT_TRUE(all.spend(UINT64_MAX));
    EXPECT_FALSE(all.spend());
    static_assert(noexcept(all.spend()));
}

TEST(DetailWorkBudget, ForInput) {
    EXPECT_EQ(WorkBudget::for_input(0).left(), WorkBudget::Floor);
    EXPECT_EQ(WorkBudget::for_input(10).left(), WorkBudget::Floor);
    EXPECT_EQ(WorkBudget::for_input(1u << 20).left(), uint64_t(1u << 20) * WorkBudget::PerUnit);
    EXPECT_EQ(WorkBudget::for_input(1000, 3, 0).left(), 3000u);
    EXPECT_EQ(WorkBudget::for_input(UINT64_MAX / 2, 4).left(), UINT64_MAX);   // saturated
    EXPECT_EQ(WorkBudget::for_input(5, 0, 7).left(), 7u);
    static_assert(WorkBudget::for_input(2, 3, 0).left() == 6);
}

TEST(DetailWorkBudget, StopsAnExponentialWalk) {
    WorkBudget budget = WorkBudget::for_input(40, 1000, 0);   // 40 000 steps for 2^41 nodes
    EXPECT_FALSE(walk(40, budget));
    EXPECT_TRUE(budget.exhausted());
    WorkBudget enough(1u << 12);
    EXPECT_TRUE(walk(10, enough));                            // 2^11 - 1 nodes
    EXPECT_FALSE(enough.exhausted());
    // the time is the budget's, linear in the input, whatever the depth
    EXPECT_LINEAR([](size_t n) { return n; }, [](size_t n) {
        WorkBudget b = WorkBudget::for_input(n, 16, 0);
        return walk(60, b);
    }, linearity::Options{.n = 10000});
}
