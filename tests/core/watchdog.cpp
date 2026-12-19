//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The per-test watchdog of the test programs (tests/common/watchdog.h,
// started by tests/main.cpp). This program run again as a child, with a
// limit of a fraction of a minute: a test that hangs (TestWatchdog.
// HangsWhenAsked, which hangs only when SGCL_TEST_WATCHDOG_HANG is set) is
// named on stderr and the child ends by abort(); tests that end in time,
// one after another for longer than the limit together, let the child end
// by itself (the deadline is each test's); a death test's child, run again
// or forked, has no watchdog; a test in a long mode (long_mode) runs past
// the limit, or to SGCL_TEST_WATCHDOG_LONG_MINUTES, and the next test has
// the limit again; a hung test holding stdio's locks is still named.
#include <tests/types.h>
#include <tests/common/watchdog.h>
#if defined(__APPLE__) || defined(__unix__)
#include <tests/common/capped_run.h>
#endif

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__) || defined(__unix__)
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

extern char** environ;

namespace {
    // This program's path
    std::string own_path() {
#if defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        if (_NSGetExecutablePath(path.data(), &size) != 0) {
            return std::string();
        }
        path.resize(std::strlen(path.c_str()));
        return path;
#else
        char buf[4096];
        const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
        return n > 0 ? std::string(buf, size_t(n)) : std::string();
#endif
    }

    struct Child {
        int exit_code = -1;   // its exit code, when it exited
        int signal = 0;       // the signal that ended it, or 0
        bool capped = false;  // the cap ended it (a dropped run, which fails the test)
        bool spawned = false;
        std::string err;   // what it wrote to stderr
    };

    // The child's cap: 300 s, a net over the minute after which the
    // hanging test ends itself when no watchdog ends it (DESIGN 1604)
    constexpr unsigned ChildCap = 300;

    // This program with `arguments`, the watchdog's limit set to `minutes`
    // and the variables `extra` added, stdout to /dev/null, stderr read
    // until it closes. No deadline of its own: the hanging test ends itself
    // after a minute when no watchdog ends it, and it runs under the tests'
    // time cap (tests/common/capped_run.h, its list form): the wrapper's
    // status is the child's exit code, 128 + the signal that ended it, or
    // 137 at the cap
    Child run_self(const std::vector<std::string>& arguments, const std::string& minutes,
                   const std::vector<std::string>& extra = {}) {
        Child child;
        std::vector<std::string> env;
        for (char** e = environ; *e; ++e) {
            if (std::strncmp(*e, "SGCL_TEST_WATCHDOG_", 19) != 0) {
                env.emplace_back(*e);
            }
        }
        env.push_back("SGCL_TEST_WATCHDOG_MINUTES=" + minutes);
        env.insert(env.end(), extra.begin(), extra.end());
        std::vector<char*> envp;
        for (auto& e : env) {
            envp.push_back(e.data());
        }
        envp.push_back(nullptr);
        std::string path = own_path();
        std::vector<std::string> args{sgcl_test::capped_perl()};
        for (const std::string& w : sgcl_test::capped_arguments(ChildCap)) {
            args.push_back(w);
        }
        args.push_back(path);
        args.insert(args.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        for (auto& a : args) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        int pipe_fd[2];
        if (path.empty() || ::pipe(pipe_fd) != 0) {
            return child;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, pipe_fd[1], 2);
        posix_spawn_file_actions_addclose(&actions, pipe_fd[0]);
        posix_spawn_file_actions_addclose(&actions, pipe_fd[1]);
        pid_t pid = 0;
        const int spawned = ::posix_spawn(&pid, args[0].c_str(), &actions, nullptr, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&actions);
        ::close(pipe_fd[1]);
        if (spawned != 0) {
            ::close(pipe_fd[0]);
            return child;
        }
        child.spawned = true;
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(pipe_fd[0], buf, sizeof buf);
            if (n > 0) {
                child.err.append(buf, size_t(n));
            } else if (n == 0 || errno != EINTR) {
                break;
            }
        }
        ::close(pipe_fd[0]);
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        if (code == 128 + SIGKILL) {
            child.capped = true;
            ADD_FAILURE() << "a dropped run: the child past its cap of " << ChildCap << " s\n" << child.err;
        } else if (code > 128) {
            child.signal = code - 128;
        } else {
            child.exit_code = code;
        }
        return child;
    }

    // The limit given to a child in seconds, the build's factor included
    double child_limit_seconds(double minutes) {
        return minutes * 60 * test_watchdog::factor();
    }
}

// The default limit: 10 minutes times the build's factor capped at 4
// (TSan's 10 would make 100 minutes, past the runner's 90-minute alarm); an
// explicit SGCL_TEST_WATCHDOG_MINUTES times the full factor
TEST(TestWatchdog, DefaultLimitStaysBelowTheRunnersAlarm) {
    const double f = test_watchdog::factor();
    const char* set = std::getenv("SGCL_TEST_WATCHDOG_MINUTES");
    if (!set || !*set) {
        EXPECT_DOUBLE_EQ(test_watchdog::limit_minutes(), 10 * (f < 4 ? f : 4));
        EXPECT_LE(test_watchdog::limit_minutes(), 40.0);
    } else {
        EXPECT_DOUBLE_EQ(test_watchdog::limit_minutes(), test_watchdog::minutes_from_environment() * f);
    }
}

// The abort line from integers alone: minutes with two decimals, rounded
// to the nearest hundredth (600 ms), the carry into the whole minutes; a
// buffer too small cuts the line and keeps its terminating zero. The
// expected texts worked out by hand: 300 ms = 0.005 min -> 0.01, 299 ms ->
// 0.00, 945 s = 15.75 min, 3 599 760 ms = 59.996 min -> 60.00
TEST(TestWatchdog, TheAbortLineIsFormattedFromIntegers) {
    using std::chrono::milliseconds;
    char line[256];
    size_t n = test_watchdog::abort_line(line, sizeof line, "Suite.Case", milliseconds(300), milliseconds(945000));
    EXPECT_EQ(std::string(line, n), "\n[watchdog] Suite.Case has run for 0.01 min (limit 15.75 min): aborting\n");
    n = test_watchdog::abort_line(line, sizeof line, "S.C", milliseconds(299), milliseconds(600000));
    EXPECT_EQ(std::string(line, n), "\n[watchdog] S.C has run for 0.00 min (limit 10.00 min): aborting\n");
    n = test_watchdog::abort_line(line, sizeof line, "S.C", milliseconds(3599760), milliseconds(0));
    EXPECT_EQ(std::string(line, n), "\n[watchdog] S.C has run for 60.00 min (limit 0.00 min): aborting\n");
    char small[16];
    n = test_watchdog::abort_line(small, sizeof small, "S.C", milliseconds(300), milliseconds(300));
    EXPECT_EQ(n, sizeof small - 1);
    EXPECT_EQ(std::string(small), std::string("\n[watchdog] S.C"));
}

// Run by the long mode's tests in a child (before HangsWhenAsked, which
// may run after it in the same child): in a long mode, then sleeps three
// times the limit (SGCL_TEST_WATCHDOG_LONG=sleep) or hangs, a minute at
// most (=hang); skipped otherwise
TEST(TestWatchdog, LongModeWhenAsked) {
    const char* mode = std::getenv("SGCL_TEST_WATCHDOG_LONG");
    if (!mode) {
        GTEST_SKIP() << "runs only in the children of TestWatchdog.ALongMode*";
    }
    test_watchdog::long_mode("SGCL_TEST_WATCHDOG_LONG");
    if (std::strcmp(mode, "hang") != 0) {
        std::this_thread::sleep_for(std::chrono::duration<double>(3 * child_limit_seconds(test_watchdog::minutes_from_environment())));
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::minutes(1)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    FAIL() << "the watchdog did not end this test within a minute";
}

// Run by NamesAHungTestAndAborts in a child: hangs (sleeps, a minute at
// most) when SGCL_TEST_WATCHDOG_HANG is set; skipped otherwise. With
// SGCL_TEST_WATCHDOG_HANG=locked it hangs holding the locks of stdout and
// stderr (a test stopped inside a printf of its own); after the minute it
// says so on stderr with write(2), the locks still held
TEST(TestWatchdog, HangsWhenAsked) {
    const char* hang = std::getenv("SGCL_TEST_WATCHDOG_HANG");
    if (!hang) {
        GTEST_SKIP() << "hangs only in the child of TestWatchdog.NamesAHungTestAndAborts";
    }
    const bool locked = std::strcmp(hang, "locked") == 0;
    if (locked) {
        ::flockfile(stdout);
        ::flockfile(stderr);
    }
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::minutes(1)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (locked) {
        static const char line[] = "the watchdog did not end this test within a minute (stdio locked)\n";
        (void)::write(2, line, sizeof line - 1);
        ::funlockfile(stderr);
        ::funlockfile(stdout);
    }
    FAIL() << "the watchdog did not end this test within a minute";
}

// Run by EachTestHasItsOwnDeadline in a child: sleeps 40 % of the limit
// (SGCL_TEST_WATCHDOG_SLEEP set; skipped otherwise)
TEST(TestWatchdog, SleepsPartOfTheLimit) {
    if (!std::getenv("SGCL_TEST_WATCHDOG_SLEEP")) {
        GTEST_SKIP() << "sleeps only in the child of TestWatchdog.EachTestHasItsOwnDeadline";
    }
    const double limit = child_limit_seconds(test_watchdog::minutes_from_environment());
    std::this_thread::sleep_for(std::chrono::duration<double>(limit * 0.4));
}

// A hung test is named with its time, and the program ends by abort()
TEST(TestWatchdog, NamesAHungTestAndAborts) {
    // 0.005 min: 0.3 s (times the build's factor), the child hanging for a minute otherwise
    const Child c = run_self({"--gtest_filter=TestWatchdog.HangsWhenAsked"}, "0.005", {"SGCL_TEST_WATCHDOG_HANG=1"});
    ASSERT_TRUE(c.spawned);
    ASSERT_EQ(c.signal, SIGABRT) << c.err;
    EXPECT_NE(c.err.find("[watchdog] TestWatchdog.HangsWhenAsked has run for "), std::string::npos) << c.err;
    EXPECT_NE(c.err.find(" min (limit "), std::string::npos) << c.err;
    EXPECT_NE(c.err.find("): aborting"), std::string::npos) << c.err;
    EXPECT_EQ(c.err.find("did not end this test"), std::string::npos) << c.err;
}

// The line is written without stdio: a test hung while it holds the locks
// of stdout and stderr is named and ended at the limit all the same (the
// line of fprintf and fflush(stdout) waited for those locks: the child
// ran its minute)
TEST(TestWatchdog, NamesAHungTestHoldingStdioLocks) {
    const Child c = run_self({"--gtest_filter=TestWatchdog.HangsWhenAsked"}, "0.005", {"SGCL_TEST_WATCHDOG_HANG=locked"});
    ASSERT_TRUE(c.spawned);
    ASSERT_EQ(c.signal, SIGABRT) << c.err;
    EXPECT_NE(c.err.find("[watchdog] TestWatchdog.HangsWhenAsked has run for "), std::string::npos) << c.err;
    EXPECT_EQ(c.err.find("did not end this test"), std::string::npos) << c.err;
}

// A test in a long mode runs past the limit (three times it) and says so;
// the next test of the same child has the limit again: it hangs and is
// ended
TEST(TestWatchdog, ALongModeTurnsTheLimitOffForItsTest) {
    const Child c = run_self({"--gtest_filter=TestWatchdog.LongModeWhenAsked:TestWatchdog.HangsWhenAsked"}, "0.005",
                             {"SGCL_TEST_WATCHDOG_LONG=sleep", "SGCL_TEST_WATCHDOG_HANG=1"});
    ASSERT_TRUE(c.spawned);
    EXPECT_NE(c.err.find("[watchdog] TestWatchdog.LongModeWhenAsked: long mode (SGCL_TEST_WATCHDOG_LONG), no limit"), std::string::npos) << c.err;
    EXPECT_EQ(c.err.find("[watchdog] TestWatchdog.LongModeWhenAsked has run for "), std::string::npos) << c.err;
    ASSERT_EQ(c.signal, SIGABRT) << c.err;
    EXPECT_NE(c.err.find("[watchdog] TestWatchdog.HangsWhenAsked has run for "), std::string::npos) << c.err;
}

// SGCL_TEST_WATCHDOG_LONG_MINUTES: the long mode's limit instead of none.
// Ten times the limit: a test of three times it ends by itself; twice the
// limit: a test that hangs is ended at it
TEST(TestWatchdog, ALongModeTakesTheLongLimitWhenGiven) {
    const Child raised = run_self({"--gtest_filter=TestWatchdog.LongModeWhenAsked"}, "0.005",
                                  {"SGCL_TEST_WATCHDOG_LONG=sleep", "SGCL_TEST_WATCHDOG_LONG_MINUTES=0.05"});
    ASSERT_TRUE(raised.spawned);
    ASSERT_EQ(raised.signal, 0) << raised.err;
    EXPECT_EQ(raised.exit_code, 0) << raised.err;
    EXPECT_NE(raised.err.find("[watchdog] TestWatchdog.LongModeWhenAsked: long mode (SGCL_TEST_WATCHDOG_LONG), limit "), std::string::npos) << raised.err;
    const Child hung = run_self({"--gtest_filter=TestWatchdog.LongModeWhenAsked"}, "0.005",
                                {"SGCL_TEST_WATCHDOG_LONG=hang", "SGCL_TEST_WATCHDOG_LONG_MINUTES=0.01"});
    ASSERT_TRUE(hung.spawned);
    ASSERT_EQ(hung.signal, SIGABRT) << hung.err;
    EXPECT_NE(hung.err.find("[watchdog] TestWatchdog.LongModeWhenAsked has run for "), std::string::npos) << hung.err;
    EXPECT_EQ(hung.err.find("did not end this test"), std::string::npos) << hung.err;
}

// Three tests of 40 % of the limit each, 120 % together: each has its own
// deadline, so none fires and the child ends by itself (60 % of the limit
// to spare per test: 1.8 s and more)
TEST(TestWatchdog, EachTestHasItsOwnDeadline) {
    const Child c = run_self({"--gtest_filter=TestWatchdog.SleepsPartOfTheLimit", "--gtest_repeat=3"}, "0.05",
                             {"SGCL_TEST_WATCHDOG_SLEEP=1"});
    ASSERT_TRUE(c.spawned);
    ASSERT_EQ(c.signal, 0) << c.err;
    EXPECT_EQ(c.exit_code, 0) << c.err;
    EXPECT_EQ(c.err.find("[watchdog]"), std::string::npos) << c.err;
    // the limit off: no watchdog thread, the tests run
    const Child off = run_self({"--gtest_filter=TestWatchdog.SleepsPartOfTheLimit"}, "0");
    ASSERT_TRUE(off.spawned);
    ASSERT_EQ(off.signal, 0) << off.err;
    EXPECT_EQ(off.exit_code, 0) << off.err;
}

// A death test's child, run again (threadsafe) or forked (fast), has no
// watchdog of its own: it does not fire on a deadline of the parent's
TEST(TestWatchdog, NotInADeathTestsChild) {
    const char* limit = std::getenv("SGCL_TEST_WATCHDOG_MINUTES");
    if (!limit || std::strtod(limit, nullptr) > 0) {
        EXPECT_TRUE(test_watchdog::active());
    }
    const std::string style = GTEST_FLAG_GET(death_test_style);
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            std::fprintf(stderr, test_watchdog::active() ? "watchdog on\n" : "watchdog off\n");
            std::fflush(stderr);
            std::_Exit(3);
        },
        ::testing::ExitedWithCode(3), "watchdog off");
    GTEST_FLAG_SET(death_test_style, "fast");
    EXPECT_EXIT(
        {
            std::fprintf(stderr, test_watchdog::active() ? "watchdog on\n" : "watchdog off\n");
            std::fflush(stderr);
            std::_Exit(3);
        },
        ::testing::ExitedWithCode(3), "watchdog off");
    GTEST_FLAG_SET(death_test_style, style);
}
#endif
