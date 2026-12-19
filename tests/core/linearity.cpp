//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tests/common/linearity.h (DESIGN 540, group c): EXPECT_LINEAR passes a
// linear and an n log n function, and fails a quadratic one, the
// deliberately quadratic code being the patterns of the audit (a
// re-parse from the start for each piece, an erase at the front, a scan
// for duplicates). measure() reports the sizes and the work it counted;
// EXPECT_TIME_RATIO compares a call with a plain twin. The work is the
// processor's count of instructions (WorkMeter), the same for the same
// work however loaded the machine is.
#include <tests/types.h>
#include <tests/common/linearity.h>

#include <gtest/gtest-spi.h>

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <string>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace {
    std::vector<uint32_t> numbers(size_t n) {
        std::vector<uint32_t> v(n);
        uint32_t x = 12345;
        for (auto& e : v) {
            x = x * 1664525u + 1013904223u;
            e = x;
        }
        return v;
    }

    uint64_t sum(const std::vector<uint32_t>& v) {
        return std::accumulate(v.begin(), v.end(), uint64_t(0));
    }

    uint64_t sorted_first(std::vector<uint32_t>& v) {
        std::sort(v.begin(), v.end());
        return v.empty() ? 0 : v.front();
    }

    // A queue read one element at a time, each read moving every element
    // after it to the front (the audit's MQTT buffer, an erase at the
    // front): quadratic. The elements are moved one by one and not by
    // vector::erase: erase is one memmove a read, which ThreadSanitizer
    // intercepts at a fixed cost of about 11 000 instructions a call (with
    // the Debug build's erase), so that its 4 000 and 16 000 reads were
    // mostly that linear cost and the ratio read 5.44, under the bound
    // of 6. Moved one by one, each move is a load and a store the sanitizer
    // checks in line, and the work is the quadratic number of moves; each
    // element passes an empty asm the optimizer cannot see through, so an
    // optimized build (loop idiom recognition) cannot make the loop one
    // memmove a read again
    size_t erase_front(std::vector<uint32_t>& v) {
        size_t reads = 0;
        for (size_t size = v.size(); size > 0; --size) {
            for (size_t i = 1; i < size; ++i) {
                uint32_t e = v[i];
                asm volatile("" : "+r"(e));   // opaque: no optimizer folds the loop into a memmove again
                v[i - 1] = e;
            }
            ++reads;
        }
        v.clear();
        return reads;
    }

    // Every element compared with each before it (a scan for duplicates)
    size_t pairs(const std::vector<uint32_t>& v) {
        size_t equal = 0;
        for (size_t i = 0; i < v.size(); ++i) {
            for (size_t j = 0; j < i; ++j) {
                equal += v[i] == v[j];
            }
        }
        return equal;
    }
}

// The meter counts instructions where the processor offers them: on every
// Mac (proc_pid_rusage), the kernel's on the process's behalf included; on
// Linux where perf_event_paranoid allows it, said when it does not. The
// same work counts the same: a running hash of 2^20 steps, each waiting
// for the one before, the least of five counts taken twice, the two within
// 1 % (the wall clock of the same calls varies by tens of percent on a
// loaded machine); the work of a system call is counted
TEST(Linearity, CountsInstructions) {
    const linearity::WorkMeter meter;
#if defined(__APPLE__)
    ASSERT_TRUE(meter.counts_instructions());
    EXPECT_TRUE(linearity::WorkMeter(true).counts_instructions());
#else
    if (!meter.counts_instructions()) {
        GTEST_SKIP() << "no instruction counter here (perf_event_paranoid, a virtual machine): "
                        "EXPECT_LINEAR and EXPECT_TIME_RATIO compare wall-clock times";
    }
#endif
    EXPECT_STREQ(meter.name(), "instructions");
    auto chain = [] {
        uint32_t h = 2166136261u;
        for (uint32_t i = 0; i < (1u << 20); ++i) {
            h = (h ^ i) * 16777619u;
        }
        return h;
    };
    // the least of five counts, twice: the count is the process's, and
    // the threads earlier tests left (a worker finishing, the collector)
    // only add to it, as in EXPECT_LINEAR's measurements (in a whole
    // tests_core run five single counts of the chain spread 2.3 %)
    double least[2] = {1e300, 1e300};
    for (auto& l : least) {
        for (int i = 0; i < 5; ++i) {
            const linearity::Quiet quiet(true);
            const double start = meter.read();
            linearity::keep(chain());
            l = std::min(l, meter.delta(start, meter.read()));
        }
    }
    EXPECT_GT(least[0], 0.0);
    EXPECT_LE(std::max(least[0], least[1]), std::min(least[0], least[1]) * 1.01)
        << least[0] * linearity::WorkMeter::nominal_rate << " and " << least[1] * linearity::WorkMeter::nominal_rate << " instructions";
#if defined(__unix__) || defined(__APPLE__)
    const linearity::WorkMeter kernel(true);
    if (kernel.counts_instructions()) {
        const double start = kernel.read();
        for (int i = 0; i < 100; ++i) {
            linearity::keep(::getppid());
        }
        EXPECT_GT(kernel.delta(start, kernel.read()), 0.0);
    }
#endif
}

// The collector held paused around a measured call (Options::
// pause_collector): a call that allocates managed memory runs and is
// measured; with pause_collector false the call may wait for a cycle
TEST(Linearity, ManagedAllocationsAndTheCollector) {
    auto strings = [](size_t n) { return n; };
    auto build = [](size_t n) {
        sgcl::vector<sgcl::string> v;
        for (size_t i = 0; i < n; ++i) {
            v.push_back(sgcl::string(std::to_string(i)));
        }
        return v.size();
    };
    EXPECT_LINEAR(strings, build, linearity::Options{.n = 1000, .max_n = size_t(1) << 18});
    EXPECT_LINEAR(strings, [&](size_t n) {
        const size_t made = build(n);
        sgcl::collector::force_collect(true);
        return made;
    }, linearity::Options{.n = 1000, .max_n = size_t(1) << 16, .pause_collector = false});
}

TEST(Linearity, PassesLinear) {
    EXPECT_LINEAR(numbers, sum);
    const auto r = linearity::measure(numbers, sum);
    EXPECT_TRUE(r.linear) << r.describe();
    EXPECT_GE(r.n, 1000u);
    EXPECT_EQ(r.factor, 4u);
    EXPECT_GT(r.t_kn, 0.0);
}

TEST(Linearity, PassesNLogN) {
    EXPECT_LINEAR(numbers, sorted_first);
}

TEST(Linearity, FailsQuadratic) {
    // one attempt where a failure is expected: more attempts would only
    // give the noise more chances to pass it
    const auto scan = linearity::measure(numbers, pairs, linearity::Options{.attempts = 1});
    EXPECT_FALSE(scan.linear) << scan.describe();
    EXPECT_GT(scan.ratio, 6.0);
    const auto front = linearity::measure(numbers, erase_front, linearity::Options{.n = 2000, .attempts = 1});
    EXPECT_FALSE(front.linear) << front.describe();
    // the macro itself reports the failure, with the measure's numbers
    // (the default three attempts: the quadratic fails each)
    EXPECT_NONFATAL_FAILURE(EXPECT_LINEAR(numbers, pairs), "ratio");
}

TEST(Linearity, Options) {
    // a function whose time does not depend on n: the calibration stops at
    // max_n, and a ratio near 1 passes
    linearity::Options o{.n = 8, .max_n = 1024};
    const auto r = linearity::measure([](size_t n) { return n; }, [](size_t n) { return n * 3; }, o);
    EXPECT_TRUE(r.linear) << r.describe();
    EXPECT_LE(r.n * r.factor, 1024u);
    // a function of the input that returns nothing: a running hash written
    // over it, each element waiting for the one before (four multiplies of
    // latency), so the time is the processor's and not the memory's. A fill
    // (std::fill, at the memory's speed, 16 MB at 4n) shares the memory
    // with every other program: built -O0 and run ten times at a load of 18
    // (2026-10-13), its ratio read 4.0 to 6.6, failing once, the hash's
    // 4.02 to 4.06 in the same runs
    EXPECT_LINEAR(numbers, [](std::vector<uint32_t>& v) {
        uint32_t h = 2166136261u;
        for (auto& e : v) {
            for (int k = 0; k < 4; ++k) {
                h = (h ^ e) * 16777619u;
            }
            e = h;
        }
    });
    // a stricter ratio than the quadratic's fails it; factor 2
    const auto two = linearity::measure(numbers, pairs, linearity::Options{.factor = 2, .max_ratio = 2.5, .attempts = 1});
    EXPECT_FALSE(two.linear) << two.describe();
    EXPECT_EQ(two.factor, 2u);
}

// EXPECT_TIME_RATIO: a call against a plain twin. The same work passes a
// ratio of 2; the work done 16 times fails a ratio of 4 (each attempt);
// times under the resolution count as it, so two cheap calls compare as 1
TEST(Linearity, TimeRatio) {
    const auto v = numbers(1 << 16);
    EXPECT_TIME_RATIO([&] { return pairs(std::vector<uint32_t>(v.begin(), v.begin() + 1000)); },
                      [&] { return pairs(std::vector<uint32_t>(v.begin(), v.begin() + 1000)); }, 2.0);
    const auto slow = linearity::compare([&] { return pairs(std::vector<uint32_t>(v.begin(), v.begin() + 1000)); },
                                         [&] { return pairs(std::vector<uint32_t>(v.begin(), v.begin() + 4000)); }, 4.0,
                                         linearity::Options{.attempts = 1});
    EXPECT_FALSE(slow.within) << slow.describe();
    EXPECT_GT(slow.ratio, 4.0);
    EXPECT_NONFATAL_FAILURE(EXPECT_TIME_RATIO([&] { return pairs(std::vector<uint32_t>(v.begin(), v.begin() + 1000)); },
                                              [&] { return pairs(std::vector<uint32_t>(v.begin(), v.begin() + 4000)); }, 4.0),
                            "ratio");
    const auto cheap = linearity::compare([] { return 1; }, [] { return 2; }, 1.0, linearity::Options{.resolution = 1e-3});
    EXPECT_TRUE(cheap.within) << cheap.describe();
    EXPECT_EQ(cheap.ratio, 1.0);
}
