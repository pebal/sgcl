//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The per-test watchdog of the test programs (tests/main.cpp): a thread that
// ends the program with abort() when ONE test runs longer than its limit,
// after a line on stderr naming the test and its time:
//
//     [watchdog] HttpServer_Tests.Pipelining has run for 10.00 min (limit 10.00 min): aborting
//
// so that a hung test is named within minutes, not found by the runner's
// alarm an hour and a half later among forty programs. The limit when
// SGCL_TEST_WATCHDOG_MINUTES is unset: 10 minutes times the build's factor
// (factor(): the sanitizers' slowdown, sanitizer_slowdown.h:
// ThreadSanitizer 10, the address sanitizer 3, UBSan 2; at least 2 in a
// build without NDEBUG) capped at 4: Release 10 min, Debug and UBSan 20,
// ASan 30, TSan 40, below the runner's alarm of 90 minutes. Chosen above
// the longest runs of 2026-10-15 (final-tests-2, whole programs, a single
// test being part of one): Release 124 s (tests_net), Debug 515 s
// (tests_crypto_portable), ASan 860 s, UBSan 129 s, TSan 945 s
// (tests_core, 15.8 min). SGCL_TEST_WATCHDOG_MINUTES set (a decimal number;
// 0 turns the watchdog off): that many minutes times the full factor.
//
// The thread sleeps on a condition variable until the running test's
// deadline (woken only when a test starts or ends), so that it neither
// allocates nor runs while a test runs: the memory meters and the
// instruction counts of tests/common/linearity.h do not see it. It is
// not started in a death test's child run again with
// --gtest_internal_run_death_test (the parent's watchdog times the test
// that runs it), and a child of fork has none (the thread is not copied
// and the listener stands down in the child: pthread_atfork), so that
// neither inherits a deadline it would fire on.
//
// The line is put together in a buffer of the thread's own, its minutes
// formatted from integers (abort_line: no snprintf, no floating-point
// formatting), and written with one write(2), then abort(): no stdio,
// whose locks the hung test may hold
// (a printf of its own stopped mid-call), so that the watchdog cannot hang
// on them itself; stdout is not flushed (what a test printed to it may be
// lost; the line on stderr is the watchdog's report). Under a sanitizer
// abort() is the sanitizer's, which flushes stdio (fflush(nullptr))
// before the real one: with a hung test holding stdout's lock the
// watchdog waited on that lock (sampled under ThreadSanitizer 2026-10-17:
// wrap_abort, fflush, flockfile) until the test let it go, and
// TestWatchdog.NamesAHungTestHoldingStdioLocks ran its minute. The
// interceptor is the sanitizers' common one, so under every sanitizer
// SIGABRT is raised with its default action instead, which ends the
// program as abort() does, without stdio.
//
// An opt-in long mode of a test (an environment variable that makes it
// run longer than the limit was chosen for: SGCL_STRESS_SCALE past 1,
// SGCL_HUGE_TESTS, SGCL_DUDECT_N, SGCL_JSON_FUZZ, SGCL_XML_FUZZ) calls
// long_mode() when it is on: the running test then has no limit, or
// SGCL_TEST_WATCHDOG_LONG_MINUTES times the full factor when that is set
// (a decimal number), and the next test has the limit again.
#pragma once

#include <tests/common/sanitizer_slowdown.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#include <io.h>
#else
#include <csignal>
#include <pthread.h>
#include <unistd.h>
#endif

namespace test_watchdog {
    // The factor of the limit in this build (the header's comment)
    inline double factor() {
        double f = sanitizer::slowdown;
#if !defined(NDEBUG)
        f = f < 2 ? 2 : f;
#endif
        return f;
    }

    // The limit of one test in minutes before factor(): SGCL_TEST_WATCHDOG_MINUTES,
    // 10 when unset or not a number; 0 or less: no watchdog. given: the
    // variable was set to a number
    inline double minutes_from_environment(bool* given = nullptr) {
        const char* text = std::getenv("SGCL_TEST_WATCHDOG_MINUTES");
        if (given) {
            *given = false;
        }
        if (!text || !*text) {
            return 10;
        }
        char* end = nullptr;
        const double minutes = std::strtod(text, &end);
        if (end == text) {
            std::fprintf(stderr, "[watchdog] SGCL_TEST_WATCHDOG_MINUTES=%s is not a number: 10 minutes\n", text);
            return 10;
        }
        if (given) {
            *given = true;
        }
        return minutes;
    }

    // The limit of one test in minutes: an explicit value times the full
    // factor, the default times the factor capped at 4 (the header)
    inline double limit_minutes() {
        bool given = false;
        const double minutes = minutes_from_environment(&given);
        const double f = factor();
        return minutes * (given ? f : (f < 4 ? f : 4));
    }

    struct State {
        std::mutex mutex;
        std::condition_variable wake;
        std::chrono::steady_clock::duration limit{};
        std::chrono::steady_clock::time_point started{};
        unsigned long long test = 0;   // the tests started so far: a new one moves the deadline
        bool running = false;
        bool lifted = false;           // the running test in a long mode without a limit (long_mode)
        std::chrono::steady_clock::duration test_limit{};   // the running test's: limit, or a long mode's
        bool stop = false;
        char name[1024] = {};          // the running test's full name, no allocation per test
        std::thread thread;
    };

    // Never destroyed: a test that ends the program with exit() leaves the
    // thread waiting on it while the statics are destroyed
    inline State*& state() {
        static State* s = nullptr;
        return s;
    }

    // In a child of fork: the listener stands down (the thread is not there
    // and the mutex may have been held by it at the fork)
    inline std::atomic<bool>& forked() {
        static std::atomic<bool> f{false};
        return f;
    }

    // The abort line's pieces, appended at `p` up to `end` (one byte kept
    // for the terminating zero): text as it is, and a time in minutes with
    // two decimals from integers alone (hundredths of a minute rounded to
    // the nearest), so that the abort path calls neither snprintf nor any
    // floating-point formatting, only write(2)
    inline void append_text(char*& p, char* end, const char* text) noexcept {
        while (*text && p + 1 < end) {
            *p++ = *text++;
        }
        *p = 0;
    }

    inline void append_minutes(char*& p, char* end, std::chrono::steady_clock::duration d) noexcept {
        long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
        ms = ms < 0 ? 0 : ms;
        const unsigned long long hundredths = (static_cast<unsigned long long>(ms) + 300) / 600;   // 600 ms a hundredth of a minute
        char digits[24];
        int n = 0;
        unsigned long long whole = hundredths / 100;
        do {
            digits[n++] = char('0' + whole % 10);
            whole /= 10;
        } while (whole);
        while (n && p + 1 < end) {
            *p++ = digits[--n];
        }
        const char fraction[4] = {'.', char('0' + hundredths / 10 % 10), char('0' + hundredths % 10), 0};
        append_text(p, end, fraction);
    }

    // The line written before abort(): "\n[watchdog] <name> has run for
    // <ran> min (limit <limit> min): aborting\n", its length returned
    inline size_t abort_line(char* line, size_t size, const char* name, std::chrono::steady_clock::duration ran,
                             std::chrono::steady_clock::duration limit) noexcept {
        char* p = line;
        char* end = line + size;
        append_text(p, end, "\n[watchdog] ");
        append_text(p, end, name);
        append_text(p, end, " has run for ");
        append_minutes(p, end, ran);
        append_text(p, end, " min (limit ");
        append_minutes(p, end, limit);
        append_text(p, end, " min): aborting\n");
        return size_t(p - line);
    }

    inline void run(State& s) {
        std::unique_lock<std::mutex> lock(s.mutex);
        while (!s.stop) {
            if (!s.running || s.lifted) {
                s.wake.wait(lock);
                continue;
            }
            const unsigned long long test = s.test;
            const auto limit = s.test_limit;
            const auto deadline = s.started + limit;
            if (s.wake.wait_until(lock, deadline, [&] { return s.stop || !s.running || s.lifted || s.test != test || s.test_limit != limit; })) {
                continue;
            }
            char line[sizeof s.name + 128];
            const size_t size = abort_line(line, sizeof line, s.name, std::chrono::steady_clock::now() - s.started, limit);
#if defined(_WIN32)
            (void)::_write(2, line, unsigned(size));
#else
            (void)::write(2, line, size);
#endif
#if (defined(SANITIZER_SLOWDOWN_TSAN) || defined(SANITIZER_SLOWDOWN_ASAN) || defined(SANITIZER_SLOWDOWN_UBSAN)) && !defined(_WIN32)
            // the header's comment: not the sanitizer's abort(), which
            // flushes stdio first
            ::signal(SIGABRT, SIG_DFL);
            ::raise(SIGABRT);
#endif
            std::abort();
        }
    }

    class Listener : public ::testing::EmptyTestEventListener {
    public:
        void OnTestStart(const ::testing::TestInfo& info) override {
            State* s = state();
            if (!s || forked().load(std::memory_order_relaxed)) {
                return;
            }
            std::lock_guard<std::mutex> lock(s->mutex);
            const char* type = info.type_param();
            const char* value = info.value_param();
            std::snprintf(s->name, sizeof s->name, "%s.%s%s%s%s%s", info.test_suite_name(), info.name(),
                          type ? " (TypeParam = " : "", type ? type : "", value ? " (GetParam() = " : "",
                          value ? value : "");
            if (type || value) {
                const size_t n = std::strlen(s->name);
                if (n + 1 < sizeof s->name) {
                    s->name[n] = ')';
                    s->name[n + 1] = 0;
                }
            }
            s->started = std::chrono::steady_clock::now();
            ++s->test;
            s->running = true;
            s->lifted = false;
            s->test_limit = s->limit;
            s->wake.notify_one();
        }

        void OnTestEnd(const ::testing::TestInfo&) override {
            State* s = state();
            if (!s || forked().load(std::memory_order_relaxed)) {
                return;
            }
            std::lock_guard<std::mutex> lock(s->mutex);
            s->running = false;
            s->wake.notify_one();
        }
    };

    // Whether this process runs a watchdog thread
    inline bool active() {
        return state() != nullptr && !forked().load(std::memory_order_relaxed);
    }

    // The running test is in an opt-in long mode (`why`: the variable that
    // turned it on): no limit for it, or SGCL_TEST_WATCHDOG_LONG_MINUTES
    // times the full factor when that is set to a number (the header). A
    // line on stderr says which; nothing when no watchdog runs
    inline void long_mode(const char* why) {
        State* s = active() ? state() : nullptr;
        if (!s) {
            return;
        }
        const char* text = std::getenv("SGCL_TEST_WATCHDOG_LONG_MINUTES");
        char* end = nullptr;
        const double minutes = text && *text ? std::strtod(text, &end) : 0;
        const bool raised = text && *text && end != text && minutes > 0;
        std::lock_guard<std::mutex> lock(s->mutex);
        if (!s->running) {
            return;
        }
        if (raised) {
            s->test_limit = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(minutes * factor() * 60));
            std::fprintf(stderr, "[watchdog] %s: long mode (%s), limit %.2f min\n", s->name, why, minutes * factor());
        } else {
            s->lifted = true;
            std::fprintf(stderr, "[watchdog] %s: long mode (%s), no limit\n", s->name, why);
        }
        std::fflush(stderr);
        s->wake.notify_one();
    }

    // Called by main before InitGoogleTest (which takes the death test's
    // flag out of argv); the listener is appended by main after it
    inline void start(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            if (std::strncmp(argv[i], "--gtest_internal_run_death_test", 31) == 0) {
                return;
            }
        }
        const double minutes = limit_minutes();
        if (!(minutes > 0)) {
            return;
        }
#if !defined(_WIN32)
        pthread_atfork(nullptr, nullptr, [] { forked().store(true, std::memory_order_relaxed); });
#endif
        State* s = new State;
        s->limit = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(minutes * 60));
        s->thread = std::thread([s] { run(*s); });
        state() = s;
    }

    // After RUN_ALL_TESTS: the thread told to end and joined
    inline void stop() {
        State* s = state();
        if (!s || forked().load(std::memory_order_relaxed)) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(s->mutex);
            s->stop = true;
            s->wake.notify_one();
        }
        s->thread.join();
    }
}
