//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compiled patterns of the fields' constraints, a thread's cache found by
// the pattern's text and bounded (package 1543, round 1: the cache was keyed
// by the pattern's address, which a mapper's freed pattern gives back to the
// next one; tests/encoding/constraint_places.cpp holds that defect's test).
// A file of its own: the bound and the count it reads are new, so the old
// code's build of constraint_places.cpp leaves this file out
#include <tests/types.h>

#include <sgcl/core/string.h>
#include <sgcl/encoding/detail/constraints.h>

#include <cstddef>
#include <string>

#include <gtest/gtest.h>

using namespace sgcl;

// A thread's cache holds at most ConstraintPatternsCap compiled patterns: one
// more than the cap distinct patterns, each finding its own regex; the cache
// stays at the cap, and a pattern that left it is compiled again rightly
TEST(ConstraintPatterns, ACacheHoldsAtMostItsCap) {
    using sgcl::encoding::detail::ConstraintPatternsCap;
    using sgcl::encoding::detail::constraint_pattern;
    using sgcl::encoding::detail::constraint_patterns_held;
    off_frame([] {
        auto text = [](size_t i) { return "^p" + std::to_string(i) + "$"; };
        auto value = [](size_t i) { return string("p" + std::to_string(i)); };
        for (size_t i = 0; i <= ConstraintPatternsCap; ++i) {
            const std::string t = text(i);
            const auto& re = constraint_pattern(t.c_str());
            ASSERT_TRUE(re.has_value()) << t;
            EXPECT_TRUE(re->contains(value(i))) << t;
            EXPECT_FALSE(re->contains(value(i + 1))) << t;
            EXPECT_LE(constraint_patterns_held(), ConstraintPatternsCap) << t;
        }
        EXPECT_EQ(constraint_patterns_held(), ConstraintPatternsCap);
        // the first one used least recently: it left, and comes back compiled again
        const std::string t0 = text(0);
        const auto& re0 = constraint_pattern(t0.c_str());
        ASSERT_TRUE(re0.has_value());
        EXPECT_TRUE(re0->contains(value(0)));
        EXPECT_FALSE(re0->contains(value(1)));
        EXPECT_EQ(constraint_patterns_held(), ConstraintPatternsCap);
        // a pattern that does not compile: none, and no value matches
        EXPECT_FALSE(constraint_pattern("(").has_value());
        EXPECT_EQ(constraint_patterns_held(), ConstraintPatternsCap);
    });
}
