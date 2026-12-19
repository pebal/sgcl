//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// EXPECT_LINEAR: whether the work of a function grows with its input no
// faster than linearly (n log n passes), for the tests of the audit's group
// (c) (DESIGN 540): a parser or a check fed a pathological input of n and of
// 4n elements must do about 4 times the work, not 16 (quadratic) or more.
//
//     EXPECT_LINEAR([](size_t n) { return std::string(n, '['); },     // the input of size n, not measured
//                   [](const std::string& s) { return parse(s); });  // the work, measured
//     EXPECT_LINEAR(gen, f, linearity::Options{.n = 50'000});
//
// The work is counted, not timed (RULES "Tests under load"): the
// processor's count of instructions retired (WorkMeter below), which a
// loaded machine does not change. The wall clock did: a thread moved to an
// efficiency core, a cache shared with a build, a sanitizer's stall made a
// linear call at 4n read 6 to 7 times the call at n (MailAuthText.
// ManyTagsAreLinear at a load of 11, XmlWriter_Tests.ManyAttributes,
// 2026-10-15); counted, the two read 4.01 to 4.02 and 4.05 to 4.07, also
// beside 32 busy processes (2026-10-16), and their quadratic forms 12.1
// and 21.1.
// The count is turned into seconds at a nominal 8e9 instructions a second
// (WorkMeter::nominal_rate), so that Options::min_seconds and
// Options::resolution keep their meaning; t_n and t_kn are such seconds.
// The count is the whole process's (every thread's: the work a test hands
// to a server's workers is counted). Where the processor offers no counter
// (WorkMeter::counts_instructions() false) the process's CPU time is used,
// else the wall clock, and the report says which was measured.
//
// The input is made by gen(n) before each measured call (a call may consume
// it). n grows (doubling, up to Options::max_n) until one call counts
// Options::min_seconds, so that the counter's grain and a constant cost do
// not decide (a call that stays under Options::resolution even at max_n
// counts as that much); then the calls at n and at factor·n run alternately,
// Options::repeats times each, and the least count of each size is taken
// (other threads of the process only add to it; the collector's cycles
// are kept out of the call, Quiet below). The test fails when
// t(factor·n) / t(n) is above Options::max_ratio (6 for the factor 4:
// linear is 4, n log n about 4.5, quadratic 16) in each of
// Options::attempts measurements; one good measurement passes.
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <utility>

#include <sgcl/core/collector.h>
#include <tests/common/sanitizer_slowdown.h>
#include <tests/common/work_meter.h>

namespace linearity {
    struct Options {
        size_t n = 1000;             // the first size tried
        size_t factor = 4;           // the second size: factor·n
        double max_ratio = 6;        // the most t(factor·n) / t(n) may be
        double min_seconds = 0.004;  // the work (nominal seconds) one call at n must reach before n stops growing
        size_t max_n = size_t(1) << 22;   // the most factor·n grows to: an input of 4 M elements, not
                                          // hundreds of MB for a call too cheap to reach min_seconds
        int repeats = 5;             // the calls of each size in a measurement, the least work kept
        int attempts = 3;            // the measurements before a failure is reported
        double resolution = 1e-6;    // work below this (nominal seconds) is not told apart (a cheap call)
        bool pause_collector = true; // no cycle inside a measured call (Quiet); false: f waits for the collector
        bool kernel = false;         // the work is mostly system calls: instructions only where the kernel's are counted
    };

    // The work done between two reads, the whole process's: instructions
    // retired (InstructionCounter); where the counter reads nothing (no
    // counter, perf_event_paranoid, a virtual machine) the process's CPU
    // time, every thread's, waits not counted (process_cpu_seconds); where
    // there is none either, the steady clock. name() says which, in every
    // report. read() gives nominal seconds: instructions / 8e9 (about what
    // an M2 performance core retires in a second of Release code); delta()
    // takes off the cost of the read itself (about 7 000 instructions on
    // macOS)
    class WorkMeter {
    public:
        static constexpr double nominal_rate = 8e9;

        // kernel: the work measured is mostly the kernel's (Options::kernel);
        // a counter of user mode alone leaves it to the CPU time
        explicit WorkMeter(bool kernel = false) {
            uint64_t first = 0, second = 0;
            instructions_ = (!kernel || counter_.kernel()) && counter_.read(first);
            if (instructions_) {
                volatile uint64_t spin = 0;
                for (int i = 0; i < 10000; ++i) {
                    spin = spin + 1;
                }
                instructions_ = counter_.read(second) && second > first;
            }
            cpu_time_ = !instructions_ && process_cpu_seconds() >= 0;
            double least = 1e300;
            for (int i = 0; i < 16; ++i) {
                const double a = read();
                least = std::min(least, read() - a);
            }
            overhead_ = instructions_ ? least : 0;
        }

        bool counts_instructions() const {
            return instructions_;
        }

        const char* name() const {
            return instructions_ ? "instructions" : cpu_time_ ? "process CPU time" : "wall clock";
        }

        double read() const {
            uint64_t n = 0;
            if (instructions_ && counter_.read(n)) {
                return double(n) / nominal_rate;
            }
            if (cpu_time_) {
                return process_cpu_seconds();
            }
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        // stop - start, the read's own cost taken off
        double delta(double start, double stop) const {
            return std::max(stop - start - overhead_, 0.0);
        }

    private:
        InstructionCounter counter_;
        bool instructions_ = false;
        bool cpu_time_ = false;
        double overhead_ = 0;
    };

    struct Result {
        bool linear = false;
        size_t n = 0;
        size_t factor = 0;
        double t_n = 0;              // seconds
        double t_kn = 0;
        double ratio = 0;            // the best of the attempts
        double max_ratio = 0;
        const char* measured = "";   // WorkMeter::name()

        std::string describe() const {
            char text[256];
            std::snprintf(text, sizeof text, "t(n=%zu) = %.3f ms, t(%zu*n) = %.3f ms (%s): ratio %.2f, at most %.2f allowed",
                          n, t_n * 1e3, factor, t_kn * 1e3, measured, ratio, max_ratio);
            return text;
        }
    };

    // The value of a call kept from the optimizer: the call is not dropped
    // as having no effect
    template<class T>
    inline void keep(const T& value) {
        asm volatile("" : : "r"(&value) : "memory");
    }

    // Around a measured call: a full cycle, waited for, and the collector
    // held paused until the call ends (Options::pause_collector), so that
    // no cycle runs inside it. The count is the process's, the collector's
    // threads included: a cycle over the garbage of the call before, or
    // one the call's own allocations started, added to it at random.
    // XmlWriter_Tests.ManyAttributes read 4.05 to 5.78 in ten runs (Release,
    // load 10), HttpLimits_Tests.RateLimitCostsTheSameWithItsTableFull 4.18
    // to 5.71 in six with a cycle waited for before each call; both 4.00 to
    // 4.06 with the collector paused as well. While it is paused the call
    // must not wait for the collector (force_collect(true), get_live_objects
    // and the other queries that wait for a cycle, its own or another
    // thread's it waits for) and its garbage stays until it returns; a
    // test whose call does either sets pause_collector = false and gets
    // the cycle before each call only
    class Quiet {
    public:
        explicit Quiet(bool pause) {
            if (pause) {
                auto [guard, objects] = sgcl::collector::get_live_objects();   // a cycle of its own, then paused
                guard_ = std::move(guard);
            } else {
                sgcl::collector::force_collect(true);
            }
        }

    private:
        sgcl::collector::pause_guard guard_;
    };

    // The work of one call of f on a fresh gen(n), in nominal seconds
    template<class Gen, class F>
    double time_once(const WorkMeter& meter, Gen& gen, F& f, size_t n, bool pause) {
        auto input = gen(n);
        double start = 0, stop = 0;
        {
            const Quiet quiet(pause);
            start = meter.read();
            if constexpr (std::is_void_v<decltype(f(input))>) {
                f(input);
            } else {
                auto r = f(input);
                keep(r);
            }
            stop = meter.read();
        }
        keep(input);
        return meter.delta(start, stop);
    }

    template<class Gen, class F>
    Result measure(Gen gen, F f, Options o = {}) {
        const WorkMeter meter(o.kernel);
        Result r;
        r.factor = o.factor;
        r.max_ratio = o.max_ratio;
        r.measured = meter.name();
        size_t n = o.n ? o.n : 1;
        time_once(meter, gen, f, n, o.pause_collector);   // the first call of a process does more (code, pages, lazy state)
        while (n <= o.max_n / (2 * o.factor) && time_once(meter, gen, f, n, o.pause_collector) < o.min_seconds) {
            n *= 2;
        }
        r.n = n;
        r.ratio = 1e300;
        for (int a = 0; a < o.attempts && !r.linear; ++a) {
            double t1 = 1e300, t2 = 1e300;
            for (int i = 0; i < o.repeats; ++i) {
                t1 = std::min(t1, time_once(meter, gen, f, n, o.pause_collector));
                t2 = std::min(t2, time_once(meter, gen, f, n * o.factor, o.pause_collector));
            }
            const double ratio = std::max(t2, o.resolution) / std::max(t1, o.resolution);
            if (ratio < r.ratio) {
                r.ratio = ratio;
                r.t_n = t1;
                r.t_kn = t2;
            }
            r.linear = ratio <= o.max_ratio;
        }
        return r;
    }

    // The work of f against the work of base (WorkMeter: instructions in
    // nominal seconds), two calls of one run: the pathological input
    // against a plain one of the same result (an option's lists against
    // none, a zone against UTC), where the defect multiplies the work and
    // no size grows. Both nullary; they run alternately, Options::repeats
    // times each, the least of each taken, Options::attempts measurements,
    // one good one passes (other threads of the process only add).
    // Options::resolution floors both: set it between a fixed call's work
    // and the defect's
    struct Comparison {
        bool within = false;
        double t_base = 0;           // seconds
        double t = 0;
        double ratio = 0;            // the best of the attempts
        double max_ratio = 0;
        const char* measured = "";   // WorkMeter::name()

        std::string describe() const {
            char text[256];
            std::snprintf(text, sizeof text, "t(base) = %.3f ms, t = %.3f ms (%s): ratio %.2f, at most %.2f allowed",
                          t_base * 1e3, t * 1e3, measured, ratio, max_ratio);
            return text;
        }
    };

    template<class F>
    double time_call(const WorkMeter& meter, F& f, bool pause) {
        double start = 0, stop = 0;
        {
            const Quiet quiet(pause);
            start = meter.read();
            if constexpr (std::is_void_v<decltype(f())>) {
                f();
            } else {
                auto r = f();
                keep(r);
            }
            stop = meter.read();
        }
        return meter.delta(start, stop);
    }

    template<class Base, class F>
    Comparison compare(Base base, F f, double max_ratio, Options o = {}) {
        const WorkMeter meter(o.kernel);
        Comparison c;
        c.max_ratio = max_ratio;
        c.measured = meter.name();
        c.ratio = 1e300;
        time_call(meter, base, o.pause_collector);   // the first calls of a process do more
        time_call(meter, f, o.pause_collector);
        for (int a = 0; a < o.attempts && !c.within; ++a) {
            double t1 = 1e300, t2 = 1e300;
            for (int i = 0; i < o.repeats; ++i) {
                t1 = std::min(t1, time_call(meter, base, o.pause_collector));
                t2 = std::min(t2, time_call(meter, f, o.pause_collector));
            }
            const double ratio = std::max(t2, o.resolution) / std::max(t1, o.resolution);
            if (ratio < c.ratio) {
                c.ratio = ratio;
                c.t_base = t1;
                c.t = t2;
            }
            c.within = ratio <= max_ratio;
        }
        return c;
    }

    // The work of one call of f, in nominal seconds (WorkMeter: the whole
    // process's instructions / 8e9), a full collection waited for first: a
    // bound on the work where a test bounded the call's wall-clock time,
    // which a loaded machine stretches and this does not (RULES,
    // tests under load). A sanitizer runs more instructions for the same
    // work: a bound is multiplied by sanitizer::work_factor
    template<class F>
    double work_of(F&& f, bool kernel = false) {
        const WorkMeter meter(kernel);
        double start = 0, stop = 0;
        {
            const Quiet quiet(false);
            start = meter.read();
            f();
            stop = meter.read();
        }
        return meter.delta(start, stop);
    }

    // SGCL_LINEARITY_VERBOSE set: every measurement printed, to place a bound
    inline void report(const std::string& text) {
        if (std::getenv("SGCL_LINEARITY_VERBOSE")) {
            std::printf("[linearity] %s\n", text.c_str());
        }
    }
}

#define EXPECT_LINEAR(...)                                                      \
    do {                                                                        \
        const ::linearity::Result sgcl_linearity_ = ::linearity::measure(__VA_ARGS__); \
        ::linearity::report(sgcl_linearity_.describe());                       \
        EXPECT_TRUE(sgcl_linearity_.linear) << sgcl_linearity_.describe();     \
    } while (0)

// EXPECT_TIME_RATIO(base, f, max_ratio[, Options]): f takes at most
// max_ratio times what base takes (linearity::compare)
#define EXPECT_TIME_RATIO(...)                                                  \
    do {                                                                        \
        const ::linearity::Comparison sgcl_comparison_ = ::linearity::compare(__VA_ARGS__); \
        ::linearity::report(sgcl_comparison_.describe());                      \
        EXPECT_TRUE(sgcl_comparison_.within) << sgcl_comparison_.describe();   \
    } while (0)
