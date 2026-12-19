//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::get_limit and io::set_limit, and the raise of the soft limit of open
// files at the runtime's first start (core/detail/resource_limit.h), given
// back to a child before its exec (exec.h: Spawn::_spawn_forked).
//
// The raise happens once per process, at a start this program has long made
// by the time a test runs, and its shell may have raised the limit already
// (a soft limit at or above the target stays). So each case of the raise
// runs in this program started again as a child with its soft limit at 256,
// macOS's default (sh's `ulimit -Sn 256`, then exec), one case per child; the
// test in the child checks, the parent reads its verdict.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <climits>
#include <csignal>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;

    constexpr uint64_t Low = 256;

    // In the child: this case's turn
    bool in_child() {
        return std::getenv("SGCL_IO_LIMITS_CHILD") != nullptr;
    }

    // In the parent: the case run in a child at a soft limit of 256; true
    // when it passed
    void run_in_child(const char* name) {
        std::string filter = "--gtest_filter=IoLimits_Tests." + std::string(name);
        io::command c("/bin/sh", "-c", "ulimit -Sn 256 && exec \"$0\" \"$1\"", io::executable().value(), string(filter));
        auto env = io::environ();
        env.push_back({"SGCL_IO_LIMITS_CHILD", "1"});
        c.env = env;
        auto out = c.combined_output();
        ASSERT_TRUE(out) << out.error().message();
        std::string text(out->as_string_view());
        EXPECT_NE(text.find("[  PASSED  ] 1 test"), std::string::npos) << text;
    }

    uint64_t soft_files() {
        return io::get_limit(io::resource::open_files).value().soft;
    }

    // The runtime started: a task on the scheduler run to its end
    void start_runtime() {
        auto t = []() -> async::task<int> { co_return 1; };
        EXPECT_EQ(async::spawn(t()).wait(), 1);
    }

    std::string shell(const char* script) {
        io::command c("/bin/sh", "-c", script);
        auto out = c.output();
        EXPECT_TRUE(out) << out.error().message();
        return out ? std::string(out->as_string_view()) : std::string();
    }
}

TEST(IoLimits_Tests, EveryResourceRead) {
    for (auto r : {io::resource::cpu_time, io::resource::file_size, io::resource::data, io::resource::stack,
                   io::resource::core_file, io::resource::resident_set, io::resource::processes,
                   io::resource::open_files, io::resource::locked_memory, io::resource::address_space}) {
        auto l = io::get_limit(r);
        ASSERT_TRUE(l) << l.error().message();
        EXPECT_LE(l->soft, l->hard);
        EXPECT_GT(l->hard, 0u);
    }
}

TEST(IoLimits_Tests, AResourceOutsideTheEnumeration) {
    auto bad = static_cast<io::resource>(77);
    auto l = io::get_limit(bad);
    ASSERT_FALSE(l);
    EXPECT_EQ(l.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(l.error().op(), "getrlimit");
    auto s = io::set_limit(bad, 1);
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(s.error().op(), "setrlimit");
    auto both = io::set_limit(bad, io::resource_limit{1, 2});
    ASSERT_FALSE(both);
    EXPECT_EQ(both.error().code(), std::errc::invalid_argument);
}

TEST(IoLimits_Tests, TheDefaultLimitIsUnlimited) {
    io::resource_limit l;
    EXPECT_EQ(l.soft, io::resource_limit::unlimited);
    EXPECT_EQ(l.hard, io::resource_limit::unlimited);
    EXPECT_EQ(l, (io::resource_limit{UINT64_MAX, UINT64_MAX}));
    EXPECT_NE(l, (io::resource_limit{1, UINT64_MAX}));
}

TEST(IoLimits_Tests, TheSoftLimitSetAndPutBack) {
    // the core file's: lowered and raised again, the hard one untouched
    auto before = io::get_limit(io::resource::core_file).value();
    ASSERT_TRUE(io::set_limit(io::resource::core_file, 0));
    auto now = io::get_limit(io::resource::core_file).value();
    EXPECT_EQ(now.soft, 0u);
    EXPECT_EQ(now.hard, before.hard);
    ASSERT_TRUE(io::set_limit(io::resource::core_file, before));
    EXPECT_EQ(io::get_limit(io::resource::core_file).value(), before);
}

TEST(IoLimits_Tests, ASoftLimitAboveTheHardOne) {
    // in a child: the hard limit lowered for good
    if (!in_child()) {
        run_in_child("ASoftLimitAboveTheHardOne");
        return;
    }
    ASSERT_TRUE(io::set_limit(io::resource::file_size, io::resource_limit{1 << 20, 1 << 20}));
    auto r = io::set_limit(io::resource::file_size, 1 << 21);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(r.error().op(), "setrlimit");
    // the hard limit raised again: refused unless the process is privileged
    if (::geteuid() != 0) {
        auto up = io::set_limit(io::resource::file_size, io::resource_limit{1 << 20, 1 << 22});
        ASSERT_FALSE(up);
        EXPECT_TRUE(up.error().is_permission()) << up.error().message();
    }
    EXPECT_EQ(io::get_limit(io::resource::file_size).value(), (io::resource_limit{1 << 20, 1 << 20}));
}

TEST(IoLimits_Tests, RaisedWhenTheRuntimeStarts) {
    if (!in_child()) {
        run_in_child("RaisedWhenTheRuntimeStarts");
        return;
    }
    ASSERT_EQ(soft_files(), Low);   // nothing raised it before the runtime
    start_runtime();
    const auto raised = io::get_limit(io::resource::open_files).value();
    EXPECT_GT(raised.soft, Low);
    EXPECT_LE(raised.soft, raised.hard);
    // more descriptors than the old limit lets a process have
    std::vector<int> fds;
    for (int i = 0; i < 200; ++i) {
        int p[2];
        ASSERT_EQ(::pipe(p), 0) << i;
        fds.push_back(p[0]);
        fds.push_back(p[1]);
    }
    EXPECT_GT(fds.back(), int(Low));
    for (int fd : fds) {
        ::close(fd);
    }
    start_runtime();   // a second start raises nothing again
    EXPECT_EQ(io::get_limit(io::resource::open_files).value(), raised);
}

TEST(IoLimits_Tests, AChildGetsTheOriginalBack) {
    if (!in_child()) {
        run_in_child("AChildGetsTheOriginalBack");
        return;
    }
    start_runtime();
    ASSERT_GT(soft_files(), Low);
    EXPECT_EQ(shell("ulimit -Sn"), "256\n");
    // the task's form, the child's exit on the reactor
    auto t = []() -> async::task<std::string> {
        io::command c("/bin/sh", "-c", "ulimit -Sn");
        auto out = co_await c.async_output();
        co_return out ? std::string(out->as_string_view()) : std::string("error");
    };
    EXPECT_EQ(async::spawn(t()).wait(), "256\n");
}

TEST(IoLimits_Tests, AForkedChildAsASpawnedOne) {
    // the fork path keeps what posix_spawn gives: the directory, the
    // streams, the environment, the process group, a failure's errno, a
    // signal ignored still ignored and one caught back to its default
    if (!in_child()) {
        run_in_child("AForkedChildAsASpawnedOne");
        return;
    }
    start_runtime();
    ASSERT_GT(soft_files(), Low);
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-limits-*").value();
    {
        io::command c("/bin/sh", "-c", "pwd -P; echo $SGCL_X; echo err >&2; ulimit -Sn");
        c.dir = dir;
        c.env = sgcl::vector<sgcl::pair<string, string>>{{"SGCL_X", "x"}};
        io::buffer err;
        c.err = err;
        auto out = c.output();
        ASSERT_TRUE(out) << out.error().message();
        char real[PATH_MAX];
        ASSERT_NE(::realpath(dir.c_str(), real), nullptr);
        EXPECT_EQ(std::string(out->as_string_view()), std::string(real) + "\nx\n256\n");
        EXPECT_EQ(std::string(err.text().as_string_view()), "err\n");
    }
    {
        io::command c("/bin/sh", "-c", "read line; echo \"<$line>\"");
        io::buffer in;
        (void)in.write(string("typed\n"));
        c.in = in;
        EXPECT_EQ(std::string(c.output().value().as_string_view()), "<typed>\n");
    }
    {
        io::command c("/bin/sh", "-c", "ps -o pgid= -p $$ | tr -d ' '; echo $$");
        c.set_pgid = true;
        auto out = c.output();
        ASSERT_TRUE(out);
        std::string text(out->as_string_view());
        auto nl = text.find('\n');
        ASSERT_NE(nl, std::string::npos);
        EXPECT_EQ(text.substr(0, nl + 1), text.substr(nl + 1)) << text;
    }
    {
        io::command c(string("/nonexistent/sgcl-limits-program"));
        auto r = c.start();
        ASSERT_FALSE(r);
        EXPECT_TRUE(r.error().is_not_found()) << r.error().message();
    }
    {
        auto ignored = ::signal(SIGUSR2, SIG_IGN);
        auto caught = ::signal(SIGUSR1, [](int) {});
        EXPECT_EQ(shell("kill -USR2 $$; echo alive"), "alive\n");
        io::command c("/bin/sh", "-c", "kill -USR1 $$; echo alive");
        auto r = c.output();
        ASSERT_FALSE(r);
        ASSERT_TRUE(c.state);
        EXPECT_EQ(c.state->signal(), SIGUSR1);
        ::signal(SIGUSR2, ignored);
        ::signal(SIGUSR1, caught);
    }
    io::remove_all(dir);
}

TEST(IoLimits_Tests, AChildOnATerminalGetsTheOriginalBack) {
    if (!in_child()) {
        run_in_child("AChildOnATerminalGetsTheOriginalBack");
        return;
    }
    start_runtime();
    ASSERT_GT(soft_files(), Low);
    io::pty p = io::open_pty().value();
    io::command c("/bin/sh", "-c", "ulimit -Sn; tty >/dev/null && echo terminal");
    ASSERT_TRUE(p.start(c));
    std::string seen(io::read_all_text(p).value().as_string_view());
    EXPECT_TRUE(c.wait());
    EXPECT_NE(seen.find("256"), std::string::npos) << seen;
    EXPECT_NE(seen.find("terminal"), std::string::npos) << seen;
}

TEST(IoLimits_Tests, TheProgramsOwnLimitInherited) {
    // set_limit of open files: the children get the program's choice, made
    // by posix_spawn again; no raise comes after it
    if (!in_child()) {
        run_in_child("TheProgramsOwnLimitInherited");
        return;
    }
    ASSERT_TRUE(io::set_limit(io::resource::open_files, 1000));
    start_runtime();
    EXPECT_EQ(soft_files(), 1000u);
    EXPECT_EQ(shell("ulimit -Sn"), "1000\n");
}

TEST(IoLimits_Tests, TheProgramsLimitAfterTheRaise) {
    if (!in_child()) {
        run_in_child("TheProgramsLimitAfterTheRaise");
        return;
    }
    start_runtime();
    ASSERT_GT(soft_files(), Low);
    ASSERT_TRUE(io::set_limit(io::resource::open_files, 2000));
    EXPECT_EQ(shell("ulimit -Sn"), "2000\n");
}

TEST(IoLimits_Tests, AHardLimitOfTheProgramsKeepsTheRaiseAway) {
    // the hard limit at the soft one: nothing to raise, nothing to give back
    if (!in_child()) {
        run_in_child("AHardLimitOfTheProgramsKeepsTheRaiseAway");
        return;
    }
    // made by the shell's limit, not set_limit, so that the raise still tries
    struct Limits {
        static void check() {
            start_runtime();
            EXPECT_EQ(soft_files(), Low);
            EXPECT_EQ(shell("ulimit -Sn"), "256\n");
        }
    };
    if (std::getenv("SGCL_IO_LIMITS_HARD")) {
        Limits::check();
        return;
    }
    std::string filter = "--gtest_filter=IoLimits_Tests.AHardLimitOfTheProgramsKeepsTheRaiseAway";
    io::command c("/bin/sh", "-c", "ulimit -Hn 256 && exec \"$0\" \"$1\"", io::executable().value(), string(filter));
    auto env = io::environ();
    env.push_back({"SGCL_IO_LIMITS_HARD", "1"});
    c.env = env;
    auto out = c.combined_output();
    ASSERT_TRUE(out) << out.error().message();
    EXPECT_NE(std::string(out->as_string_view()).find("[  PASSED  ] 1 test"), std::string::npos) << std::string(out->as_string_view());
}

#endif
