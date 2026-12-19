//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The budget of the collector's helpers (collector.h: HelperBudget), the
// policy of WorkerPool apart from its threads: a ladder of rungs
// min(ceiling, config::helpers_budget_start << k), switched on at rung 0,
// a rung up for a cycle that ends behind with the live memory grown past
// twice the rung's level (lost ground), held by one behind without it, a rung
// down for every two calm cycles in a row and a full cycle ended calm since
// the last step down (none while the last full cycle ended behind: DESIGN
// 1642), the way down the way up in reverse, off below rung 0; a pass takes
// the fewer of the budget and its work, the stack scan (regardless) and the
// stepper (forced) no budget. A decision without the kind of the cycle
// before counts that cycle as a full one, which the tests of the rest of
// the rule do.
#include <tests/types.h>
#include <src/core/detail/collector.h>   // the engine's collector, the library's own header

#include <algorithm>
#include <cstdint>
#include <thread>
#include <vector>

using sgcl::detail::HelperBudget;

namespace {
    constexpr int64_t MB = int64_t(1) << 20;
    constexpr size_t Threshold = 256;   // a pass's threshold of work (config::sweep_page_threshold)

    unsigned start_of(unsigned ceiling) {
        return std::max(1u, std::min(ceiling, config::helpers_budget_start));
    }

    // The live memory past the level of a rung that counts as lost
    // ground: twice the level and HelperBudget::GrowthSlack
    int64_t past(int64_t level) {
        return 2 * level + HelperBudget::GrowthSlack + 1;
    }

    // The budgets after each cycle behind, the heap past twice the level
    // at every one (the collector losing ground), from the switch on,
    // until a cycle leaves it where it was; `live` ends at the last one
    std::vector<unsigned> way_up(HelperBudget& b, int64_t& live) {
        std::vector<unsigned> rungs;
        live = 64 * MB;
        b.decide(live, true);
        rungs.push_back(b.budget());
        for (int i = 0; i < 64; ++i) {
            live = past(live);
            b.decide(live, true);
            if (b.budget() == rungs.back()) {
                break;
            }
            rungs.push_back(b.budget());
        }
        return rungs;
    }

    std::vector<unsigned> way_up(HelperBudget& b) {
        int64_t live = 0;
        return way_up(b, live);
    }

    // The budgets after every second calm cycle, until off (0); the
    // budget after the first of each pair must not have moved
    std::vector<unsigned> way_down(HelperBudget& b, int64_t live = 64 * MB) {
        std::vector<unsigned> rungs{b.budget()};
        for (int i = 0; i < 64 && b.enabled(); ++i) {
            const auto before = b.budget();
            b.decide(live, false);
            EXPECT_EQ(b.budget(), before) << "one calm cycle moved the budget";
            b.decide(live, false);
            rungs.push_back(b.budget());
        }
        return rungs;
    }

    bool policy_on() {
        return config::helpers_growth_threshold != 0;
    }
}

// The ceiling: config::sweep_threads_max, or one less than the hardware
// threads and at least 1; at most 253, the marking's numbers of its
// threads being a byte with 0 and Page::Listed taken; a ceiling of 0
// given is taken for 1
TEST(HelperBudget_Tests, TheCeiling) {
    static_assert(HelperBudget::MaxCeiling == 253);
    static_assert(HelperBudget::MaxCeiling + 1 < detail::Page::Listed);   // the collector's thread numbered too
    auto threads = std::thread::hardware_concurrency();
    if (config::sweep_threads_max) {
        EXPECT_EQ(HelperBudget::default_ceiling(), std::min<size_t>(config::sweep_threads_max, 253));
    } else {
        EXPECT_EQ(HelperBudget::default_ceiling(), threads > 1 ? std::min(threads - 1, 253u) : 1u);
    }
    EXPECT_GE(HelperBudget::default_ceiling(), 1u);
    EXPECT_EQ(HelperBudget(0).ceiling(), 1u);
    EXPECT_EQ(HelperBudget(5).ceiling(), 5u);
    EXPECT_EQ(HelperBudget(253).ceiling(), 253u);
    EXPECT_EQ(HelperBudget(254).ceiling(), 253u);
    EXPECT_EQ(HelperBudget(1000).ceiling(), 253u);
    EXPECT_EQ(HelperBudget(1000).workers(0, Threshold, false, 1000), 253u);   // forced, at the ceiling
}

// Off at first; a cycle behind switches the helpers on with the start
// budget, clamped to the ceiling (a ceiling of 1 starts at 1)
TEST(HelperBudget_Tests, SwitchedOnByACycleBehindWithTheStartBudget) {
    if (!policy_on()) {
        GTEST_SKIP() << "helpers_growth_threshold 0: always on";
    }
    for (unsigned ceiling : {1u, 2u, 8u, 23u}) {
        HelperBudget b(ceiling);
        EXPECT_FALSE(b.enabled());
        EXPECT_EQ(b.budget(), 0u);
        b.decide(0, false);
        EXPECT_FALSE(b.enabled()) << ceiling;
        b.decide(0, true);
        EXPECT_TRUE(b.enabled()) << ceiling;
        EXPECT_EQ(b.budget(), start_of(ceiling)) << ceiling;
    }
}

// Growth switches them on too: helpers_growth_threshold over the lowest
// live memory seen while off, the steps of a steady growth added up
TEST(HelperBudget_Tests, SwitchedOnByGrowthWithTheStartBudget) {
    if (!policy_on()) {
        GTEST_SKIP() << "helpers_growth_threshold 0: always on";
    }
    const auto growth = (int64_t)config::helpers_growth_threshold;
    HelperBudget b(8);
    b.decide(growth - 1, false);   // from 0: one byte short
    EXPECT_FALSE(b.enabled());
    b.decide(growth, false);
    EXPECT_TRUE(b.enabled());
    EXPECT_EQ(b.budget(), start_of(8));
}

// The ladder up and down: 2, 4, 8, 16, 23 and back 23, 16, 8, 4, 2, off
// for a ceiling of 23 (24 hardware threads); 2, 4, 8, 16 and back for a
// ceiling that is a power of two; 1 and off for a ceiling below the start
TEST(HelperBudget_Tests, TheWayDownIsTheWayUpInReverse) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    using Rungs = std::vector<unsigned>;
    {
        HelperBudget b(23);
        EXPECT_EQ(way_up(b), (Rungs{2, 4, 8, 16, 23}));
        EXPECT_EQ(way_down(b), (Rungs{23, 16, 8, 4, 2, 0}));
        EXPECT_FALSE(b.enabled());
    }
    {
        HelperBudget b(16);
        EXPECT_EQ(way_up(b), (Rungs{2, 4, 8, 16}));
        EXPECT_EQ(way_down(b), (Rungs{16, 8, 4, 2, 0}));
    }
    {
        HelperBudget b(1);
        EXPECT_EQ(way_up(b), (Rungs{1}));
        EXPECT_EQ(way_down(b), (Rungs{1, 0}));
    }
    {
        HelperBudget b(3);
        EXPECT_EQ(way_up(b), (Rungs{2, 3}));
        EXPECT_EQ(way_down(b), (Rungs{3, 2, 0}));
    }
}

// A cycle behind between two calm ones starts the count of calm cycles
// again, and a rung down needs two calm cycles of its own after the last
TEST(HelperBudget_Tests, TwoCalmCyclesInARowPerRungDown) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    int64_t live = 0;
    way_up(b, live);
    ASSERT_EQ(b.budget(), 23u);
    b.decide(live, false);
    b.decide(live * 4, true);   // at the ceiling: stays, however much it grew
    EXPECT_EQ(b.budget(), 23u);
    b.decide(live, false);
    EXPECT_EQ(b.budget(), 23u);
    b.decide(live, false);
    EXPECT_EQ(b.budget(), 16u);   // the level: `live` now
    b.decide(live, false);        // the first calm cycle after the step down
    EXPECT_EQ(b.budget(), 16u);
    b.decide(past(live), true);   // lost ground: a rung up again
    EXPECT_EQ(b.budget(), 23u);
    b.decide(live, false);
    b.decide(live, false);
    EXPECT_EQ(b.budget(), 16u);
    b.decide(live, false);
    b.decide(live, false);
    EXPECT_EQ(b.budget(), 8u);
}

// Behind is no reason to climb by itself: a cycle behind with the heap
// where it was, or grown to no more than twice the rung's level and the
// slack, holds the rung; past that it climbs. A small heap's few pages of
// noise are inside the slack, a third more at every cycle (a program's
// first cycles) below the doubling
TEST(HelperBudget_Tests, ClimbsOnlyWhenBehindAndLosingGround) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    const int64_t level = 100 * MB;
    b.decide(level, true);   // switched on: rung 0, at this level
    ASSERT_EQ(b.budget(), 2u);
    for (int i = 0; i < 100; ++i) {
        b.decide(level, true);   // behind, flat
    }
    EXPECT_EQ(b.budget(), 2u);
    int64_t third = level;
    for (int i = 0; i < 2; ++i) {
        third += third / 3;
        b.decide(third, true);   // a third more twice: under the doubling
    }
    EXPECT_EQ(b.budget(), 2u);
    b.decide(past(level) - 1, true);   // at the edge: not past it
    EXPECT_EQ(b.budget(), 2u);
    b.decide(past(level), true);
    EXPECT_EQ(b.budget(), 4u);
    HelperBudget small(23);
    small.decide(2 * MB, true);
    small.decide(4 * MB + HelperBudget::GrowthSlack, true);   // three times a 2 MB heap and more, under the floor's doubling
    EXPECT_EQ(small.budget(), 2u);
    small.decide(-1 * MB, true);   // the counters a moment apart may read below: nothing
    EXPECT_EQ(small.budget(), 2u);
}

// The level is never below helpers_growth_threshold: a heap switched on
// at a megabyte (a program's first cycles) and grown in its warm-up to
// tens of megabytes climbs only past twice the floor, not at 2, 4, 8 MB
TEST(HelperBudget_Tests, TheLevelHasTheGrowthThresholdAsItsFloor) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    const auto floor = (int64_t)config::helpers_growth_threshold;
    HelperBudget b(23);
    b.decide(1 * MB, true);
    ASSERT_EQ(b.budget(), 2u);
    for (int64_t live = 2 * MB; live < past(floor); live *= 2) {
        b.decide(live, true);   // doublings of the megabyte, all under the floor's
    }
    EXPECT_EQ(b.budget(), 2u);
    b.decide(past(floor) - 1, true);
    EXPECT_EQ(b.budget(), 2u);
    b.decide(past(floor), true);
    EXPECT_EQ(b.budget(), 4u);
}

// The level is the live memory when the rung was taken, not the previous
// cycle's: a spike that climbs a rung sets the level there, and the cycles
// back below it and up again by less than the climb's margin over it hold
// the rung, however much they grew over the cycle before
TEST(HelperBudget_Tests, TheLevelIsTheRungsNotThePreviousCycles) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    const int64_t level = 100 * MB;
    b.decide(level, true);
    const int64_t spike = past(level);
    b.decide(spike, true);
    ASSERT_EQ(b.budget(), 4u);
    for (int i = 0; i < 50; ++i) {
        b.decide(level, true);              // back down
        b.decide(past(level), true);        // past the old level, not the spike's
        b.decide(past(spike) - 1, true);    // up to the edge of the spike's
    }
    EXPECT_EQ(b.budget(), 4u);
    b.decide(past(spike), true);
    EXPECT_EQ(b.budget(), 8u);
}

// A cycle behind without lost ground is not calm either: between two calm
// cycles it starts their count again
TEST(HelperBudget_Tests, BehindWithoutLostGroundIsNotCalm) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    int64_t live = 0;
    way_up(b, live);
    ASSERT_EQ(b.budget(), 23u);
    for (int i = 0; i < 20; ++i) {
        b.decide(live, false);
        b.decide(live, true);   // behind, flat: holds, and the calm count from 0
    }
    EXPECT_EQ(b.budget(), 23u);
    b.decide(live, false);
    b.decide(live, false);
    EXPECT_EQ(b.budget(), 16u);
}

// Two calm cycles at rung 0 switch the helpers off; the growth is measured again
// from the live memory at that cycle, and a cycle behind switches them on
// with the start budget again
TEST(HelperBudget_Tests, OffBelowOne) {
    if (!policy_on()) {
        GTEST_SKIP() << "helpers_growth_threshold 0: always on";
    }
    const auto growth = (int64_t)config::helpers_growth_threshold;
    HelperBudget b(8);
    b.decide(100 * MB, true);
    ASSERT_TRUE(b.enabled());
    int calm = 0;
    while (b.enabled() && calm < 64) {
        b.decide(100 * MB, false);
        ++calm;
    }
    EXPECT_FALSE(b.enabled());
    EXPECT_EQ(b.budget(), 0u);
    EXPECT_EQ(calm, 2);   // from rung 0: two calm cycles
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0), 0u);
    b.decide(100 * MB + growth - 1, false);   // growth from the floor at the switch-off
    EXPECT_FALSE(b.enabled());
    b.decide(100 * MB + growth, false);
    EXPECT_TRUE(b.enabled());
    EXPECT_EQ(b.budget(), start_of(8));
    while (b.enabled()) {
        b.decide(100 * MB + growth, false);
    }
    b.decide(0, true);
    EXPECT_EQ(b.budget(), start_of(8));
}

// A pass takes the fewer of the budget and the helpers its work is worth
// (one per quarter of the threshold), up to the ceiling; none below the
// threshold or while off
TEST(HelperBudget_Tests, APassTakesTheFewerOfBudgetAndWork) {
    if (!policy_on()) {
        GTEST_SKIP() << "helpers_growth_threshold 0: always on";
    }
    HelperBudget b(8);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0), 0u);   // off
    int64_t live = 64 * MB;
    b.decide(live, true);
    const auto budget = b.budget();
    EXPECT_EQ(b.workers(Threshold - 1, Threshold, false, 0), 0u);
    EXPECT_EQ(b.workers(0, Threshold, false, 0), 0u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0), std::min(budget, 8u));   // the budget is the fewer
    for (int i = 0; i < 16 && b.budget() < 8; ++i) {
        live = past(live);
        b.decide(live, true);
    }
    ASSERT_EQ(b.budget(), 8u);
    EXPECT_EQ(b.workers(Threshold, Threshold, false, 0), 4u);          // the work is the fewer: 4 quarters
    EXPECT_EQ(b.workers(Threshold * 3 / 2, Threshold, false, 0), 6u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0), 8u);    // the ceiling
    EXPECT_EQ(b.workers(SIZE_MAX, Threshold, false, 0), 8u);
}

// The stack scan (regardless) takes the work's count up to the ceiling,
// on or off, whatever the budget; the stepper's forced count stands, up
// to the ceiling, whatever the work, the budget and the switch
TEST(HelperBudget_Tests, RegardlessAndForcedTakeNoBudget) {
    HelperBudget b(8);
    if (policy_on()) {
        EXPECT_EQ(b.workers(100 * Threshold, Threshold, true, 0), 8u);   // off
        EXPECT_EQ(b.workers(Threshold, Threshold, true, 0), 4u);
        EXPECT_EQ(b.workers(Threshold - 1, Threshold, true, 0), 0u);
        b.decide(0, true);
        ASSERT_LT(b.budget(), 8u);
    }
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, true, 0), 8u);
    EXPECT_EQ(b.workers(0, Threshold, false, 3), 3u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 7), 7u);
    EXPECT_EQ(b.workers(0, Threshold, true, 30), 8u);
    HelperBudget off(8);
    EXPECT_EQ(off.workers(0, Threshold, false, 2), 2u);
}

// While the releaser gives a batch back (collector.h: PageReleaser), it
// counts against the ceiling: a pass takes at most ceiling - 1 helpers,
// the stack scan too, so that the collector, its helpers and the releaser
// are no more runnable threads than the hardware has; the stepper's forced
// count stands; a ceiling of 1 leaves no helper
TEST(HelperBudget_Tests, TheReleaserCountsAgainstTheCeiling) {
    HelperBudget b(8);
    int64_t live = 64 * MB;
    if (policy_on()) {
        b.decide(live, true);
        for (int i = 0; i < 16 && b.budget() < 8; ++i) {
            live = past(live);
            b.decide(live, true);
        }
    } else {
        b.decide(0, false);
    }
    ASSERT_EQ(b.budget(), 8u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0, false), 8u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0, true), 7u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, true, 0, true), 7u);    // the stack scan
    EXPECT_EQ(b.workers(Threshold, Threshold, false, 0, true), 4u);         // under the ceiling, the work's count
    EXPECT_EQ(b.workers(Threshold - 1, Threshold, false, 0, true), 0u);
    EXPECT_EQ(b.workers(0, Threshold, false, 8, true), 8u);                 // forced: unchanged
    HelperBudget one(1);
    EXPECT_EQ(one.workers(100 * Threshold, Threshold, true, 0, true), 0u);
    EXPECT_EQ(one.workers(100 * Threshold, Threshold, true, 0, false), 1u);
}

// helpers_growth_threshold 0 (measurements, tests): always on, the budget
// at the ceiling from the first decision on
TEST(HelperBudget_Tests, AlwaysOnModeIsTheCeiling) {
    if (policy_on()) {
        GTEST_SKIP() << "needs -DSGCL_HELPERS_GROWTH_THRESHOLD=0";
    }
    HelperBudget b(8);
    b.decide(0, false);
    EXPECT_TRUE(b.enabled());
    EXPECT_EQ(b.budget(), 8u);
    EXPECT_EQ(b.workers(100 * Threshold, Threshold, false, 0), 8u);
}

// DESIGN 595: marking takes the helpers by the objects the previous cycle
// marked, against config::mark_object_threshold (64 K by default). The
// cycles of async.timeoutpar mark 140 K to 800 K objects: with the
// threshold at 1 M none of them took a helper, whatever the budget; now
// each takes the whole budget once it is up (one helper per quarter of the
// threshold, 16 K objects: 140 K is 8 of them). Off, the policy gives none.
TEST(HelperBudget_Tests, MidSizeMarkingTakesTheBudgetWhileOn) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    const size_t threshold = config::mark_object_threshold;
    HelperBudget b(8);
    for (size_t marked : {size_t(140'000), size_t(300'000), size_t(800'000)}) {
        EXPECT_EQ(b.workers(marked, threshold, false, 0), 0u) << marked;   // off
    }
    int64_t live = 64 * MB;
    b.decide(live, true);
    ASSERT_EQ(b.budget(), 2u);
    EXPECT_EQ(b.workers(140'000, threshold, false, 0), 2u);   // the budget is the fewer
    for (int i = 0; i < 16 && b.budget() < 8; ++i) {
        live = past(live);
        b.decide(live, true);
    }
    ASSERT_EQ(b.budget(), 8u);
    for (size_t marked : {size_t(140'000), size_t(300'000), size_t(800'000)}) {
        EXPECT_EQ(b.workers(marked, threshold, false, 0), 8u) << marked;
    }
    EXPECT_EQ(b.workers(64 * 1024 - 1, threshold, false, 0), 0u);   // under the threshold: alone
    EXPECT_EQ(b.workers(64 * 1024, threshold, false, 0), 4u);       // at it: 4 quarters
    EXPECT_EQ(b.workers(100'000, threshold, false, 0), 6u);         // 100000 / 16384 = 6
}

// DESIGN 1642, 1645: the young cycles of a large live set that stays flat
// are calm while its full cycles end behind. They do not step the rung down
// past a full cycle that ended behind: any number of them holds the rung,
// and the first calm full cycle after them is one step down (the two calm
// cycles counted before it wait for it), then the young cycles hold again.
// Before the condition two calm young cycles stepped the rung down, so the
// full cycle that followed marked with 2 helpers or none.
TEST(HelperBudget_Tests, AFlatHeapsCalmYoungCyclesDoNotStepDownPastAFullCycleBehind) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    int64_t live = 64 * MB;
    b.decide(live, true, false);
    for (int i = 0; i < 2; ++i) {
        live = past(live);
        b.decide(live, true, false);   // young cycles behind, losing ground: 2, 4, 8
    }
    ASSERT_EQ(b.budget(), 8u);
    b.decide(live, true, true);   // a full cycle ended behind, the heap flat: holds
    EXPECT_EQ(b.budget(), 8u);
    for (int i = 0; i < 100; ++i) {
        b.decide(live, false, false);   // calm young cycles
    }
    EXPECT_EQ(b.budget(), 8u) << "calm young cycles stepped the rung down past a full cycle that ended behind";
    b.decide(live, false, true);   // the full cycle ended calm: one step
    EXPECT_EQ(b.budget(), 4u);
    for (int i = 0; i < 100; ++i) {
        b.decide(live, false, false);
    }
    EXPECT_EQ(b.budget(), 4u) << "a step down without a calm full cycle of its own";
    b.decide(live, true, true);   // a full cycle behind again: holds, and takes nothing back
    EXPECT_EQ(b.budget(), 4u);
    for (int i = 0; i < 100; ++i) {
        b.decide(live, false, false);
    }
    EXPECT_EQ(b.budget(), 4u);
}

// One rung a calm full cycle: from the ceiling, a full cycle ended calm and
// seven calm young cycles after it are one step each time, the way down the
// way up in reverse, and off from rung 0 the same way
TEST(HelperBudget_Tests, OneRungPerCalmFullCycle) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    int64_t live = 0;
    way_up(b, live);
    ASSERT_EQ(b.budget(), 23u);
    std::vector<unsigned> rungs{b.budget()};
    for (int i = 0; i < 16 && b.enabled(); ++i) {
        b.decide(live, false, true);   // the cycle before was full and calm
        for (int k = 0; k < 7; ++k) {
            b.decide(live, false, false);
        }
        rungs.push_back(b.budget());
    }
    EXPECT_EQ(rungs, (std::vector<unsigned>{23, 16, 8, 4, 2, 0}));
    EXPECT_FALSE(b.enabled());
}

// Only a full cycle that ends behind takes a calm full one back: a young
// cycle behind starts the count of calm cycles again and holds the rung, and
// the calm full cycle before it still counts for the next step down
TEST(HelperBudget_Tests, AYoungCycleBehindTakesNoCalmFullCycleBack) {
    if (!policy_on() || config::helpers_budget_start != 2) {
        GTEST_SKIP() << "the sequences of the default policy (helpers_budget_start 2)";
    }
    HelperBudget b(23);
    int64_t live = 0;
    way_up(b, live);
    ASSERT_EQ(b.budget(), 23u);
    b.decide(live, false, true);    // a calm full cycle
    b.decide(live, true, false);    // a young cycle behind, flat: holds
    EXPECT_EQ(b.budget(), 23u);
    b.decide(live, false, false);
    EXPECT_EQ(b.budget(), 23u);     // one calm cycle since
    b.decide(live, false, false);
    EXPECT_EQ(b.budget(), 16u);     // two, and the calm full cycle before them
    b.decide(live, false, true);    // a calm full cycle
    b.decide(live, true, true);     // a full cycle behind: takes it back
    b.decide(live, false, false);
    b.decide(live, false, false);
    b.decide(live, false, false);
    EXPECT_EQ(b.budget(), 16u);
}

// Off from rung 0 waits for a calm full cycle too: switched on by a cycle
// behind, the helpers stay on through calm young cycles, and the first calm
// full cycle switches them off
TEST(HelperBudget_Tests, OffFromRungZeroWaitsForACalmFullCycle) {
    if (!policy_on()) {
        GTEST_SKIP() << "helpers_growth_threshold 0: always on";
    }
    HelperBudget b(8);
    b.decide(100 * MB, true, false);
    ASSERT_TRUE(b.enabled());
    for (int i = 0; i < 50; ++i) {
        b.decide(100 * MB, false, false);
    }
    EXPECT_TRUE(b.enabled());
    EXPECT_EQ(b.budget(), start_of(8));
    b.decide(100 * MB, false, true);
    EXPECT_FALSE(b.enabled());
    EXPECT_EQ(b.budget(), 0u);
}
