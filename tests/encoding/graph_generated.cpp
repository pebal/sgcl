//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools under the generator of walks (tests/encoding/graph_generated.h,
// package 1504, round 5): values of random shapes nested past every bound of
// the check, a leaf's own code that changes one of its holders at a random
// moment, each of the five tools in both orders of the two that walk two
// values, the getter off and on. Deterministic by its seed: the count of
// cases, of each class and of the fired cases is asserted, so a class that
// grows or a case that stops firing is seen; every case keeps the property
// (graph_generated.h: a strict case throws the tool's std::logic_error and
// reads no destroyed object, the others read no destroyed object).
#include <tests/encoding/graph_generated.h>
#include <tests/types.h>
#include <sgcl/encoding/encoding.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace graph_generated;

    struct tally {
        int cases = 0;
        int fired = 0;
        int violations = 0;
        int classes[c_classes] = {};
        int by_extension = 0, gap_object = 0, key_fire = 0, nested_object = 0;   // the cases that reached round 5's four shapes
        int first[c_classes] = {};   // the first violating case of a class, 1-based
    };

    // GRAPH_GENERATED_TRACE=1: a line on stderr for each case;
    // GRAPH_GENERATED_FROM=n: the cases from the n-th (1-based) on;
    // GRAPH_GENERATED_ONLY=k: k cases of them
    tally run_seeded(uint64_t seed, int count, int print) {
        tally t;
        trace_cases = std::getenv("GRAPH_GENERATED_TRACE") != nullptr;
        const char* from = std::getenv("GRAPH_GENERATED_FROM");
        const int first_case = from ? std::atoi(from) - 1 : 0;
        const char* only = std::getenv("GRAPH_GENERATED_ONLY");   // that many cases from the first
        const int last_case = only ? first_case + std::atoi(only) : count;
        for (int i = first_case > 0 ? first_case : 0; i < count && i < last_case; ++i) {
            if (trace_cases) {
                std::fprintf(stderr, "%d ", i + 1);
            }
            source src = source::seeded(seed * 1000003ull + uint64_t(i));
            const outcome o = run_case(src);
            ++t.cases;
            ++t.classes[o.d.cls];
            t.fired += o.d.cls != c_not_fired;
            t.by_extension += o.d.by_extension;
            t.gap_object += o.d.gap_object;
            t.key_fire += o.d.key_fire;
            t.nested_object += o.d.nested_object;
            if (o.violation) {
                ++t.violations;
                if (!t.first[o.d.cls]) {
                    t.first[o.d.cls] = i + 1;
                }
                if (print-- > 0 || trace_cases) {
                    std::fprintf(trace_cases ? stderr : stdout, "case %d: %s: %s\n", i + 1, describe_case(o).c_str(), o.why.c_str());
                }
            }
            collector::force_collect(true);
        }
        std::printf("cases %d fired %d violations %d; shapes: by the extension %d, unread before an object %d, a key's text %d, an object of a whole value %d\n",
                    t.cases, t.fired, t.violations, t.by_extension, t.gap_object, t.key_fire, t.nested_object);
        for (int k = 0; k < c_classes; ++k) {
            std::printf("  %-16s %5d  first violation %d\n", class_names[k], t.classes[k], t.first[k]);
        }
        return t;
    }
}

// The seeded run: every case keeps the property (no violation), and every
// class and each of the four shapes round 5 found (a holder read only by the
// extension past the newest 4, R4-2; one the test leaves unread at a leaf an
// object of no record follows, R4-1; a change made by a map key's own
// to_text; diff_fields' leaf in an object reached through a tuple, which a
// nested deep_equal compares after the value) is reached by some case, so that a later change of the generator
// cannot lose one silently (skipped and not_fired may stay empty). On
// 507e010c6 the run found R4-2 at case 116, R4-1 at case 442, the key's crash
// (SIGSEGV) at case 405 and the fourth's crash (SIGSEGV) at case 741
TEST(GraphGenerated_Tests, GeneratedWalksKeepTheProperty) {
    const tally t = run_seeded(1504, 3000, 40);
    EXPECT_EQ(t.violations, 0);
    if (std::getenv("GRAPH_GENERATED_FROM") || std::getenv("GRAPH_GENERATED_ONLY")) {
        return;   // a part of the run, by hand
    }
    EXPECT_EQ(t.cases, 3000);
    for (int k : {c_strict, c_after_last_read, c_finished, c_map_entry, c_map_in_order}) {
        EXPECT_GT(t.classes[k], 0) << class_names[k];
    }
    EXPECT_GT(t.by_extension, 0);
    EXPECT_GT(t.gap_object, 0);
    EXPECT_GT(t.key_fire, 0);
    EXPECT_GT(t.nested_object, 0);
}

// The smallest shape of the fourth class the run found, its case run alone:
// diff_fields, b's leaf inside an object reached through a tuple (compared
// whole by a nested deep_equal, which compares the objects it meets after
// the value, diff_fields' values still open) empties a vector of b inside
// that object. On 507e010c6 the process ended (SIGSEGV): no barrier stood
// over those objects, the vector lay past the 16 read from the root, and the
// test read the newest values through the destroyed containers. In a child
// process, so that such an end is a failure of this test alone
TEST(GraphGenerated_Tests, TupleObjectInDiffFields) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    source src = source::seeded(1504 * 1000003ull + 740);   // case 741 of the seeded run
                    const outcome o = run_case(src);
                    std::printf("%s%s%s\n", describe_case(o).c_str(), o.violation ? ": " : "", o.why.c_str());
                    EXPECT_TRUE(o.d.nested_object);
                    EXPECT_EQ(o.d.cls, c_strict);
                    EXPECT_FALSE(o.violation) << o.why;
                    EXPECT_TRUE(o.threw);
                    collector::force_collect(true);
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}
