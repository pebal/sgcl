//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The time cap of the tests' oracle runs (tests/common/capped_run.h, which
// compress_test's capped_command and run_capped name; DESIGN 1591, 1596)
// against the form it replaced, `perl -e 'alarm N; exec @ARGV' program`,
// which sends SIGALRM to the program alone. Three programs, each printing
// the pids of the sleeps it starts:
// - one that ignores SIGALRM (a Go program takes it and goes on; here a
//   shell whose `trap "" ALRM` its sleep inherits), waiting for a sleep;
// - one whose child outlives it: it starts a sleep and exits at once, the
//   sleep holding the test's pipe;
// - one whose children outlive the alarm that ends it: a shell waiting for
//   two sleeps, which the alarm ends and they do not.
// Under the alarm none of the three ends within 2 s past the later of its
// cap of 1 s and the moment its pids were all printed (read on the
// condition, a net of 15 s; each run in a process group of the test's own,
// killed whole afterwards, so nothing is left on any road); under the
// helper each ends within the cap and a net, and every sleep is gone. The
// sleeps last 20 s; the nets of 15 s stand for a loaded machine (RULES
// section 7 "Under load"), below the 20 s of a run the cap does not end.
// Fails on 67868d962: the first copy of the helper (tests/compress/common.h,
// package 1591) killed the group at the cap but not after the program
// ended, so the child that outlives its program held the pipe for its 20 s.
// And a program run_capped started ends when the test process that started
// it is killed (TheProgramEndsWithItsCaller; the program sleeps 100 s, far
// past the net of 15 s): fails on 67868d962 and on round 0 of package 1596
// (ea43b2b90), where the wrapper did not follow the test's death. The forms of the helper: capped_run_forms.cpp.
#include <tests/types.h>
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

using namespace compress_test;

namespace {
    // The three programs, each a command for the shell, and how many pids it prints
    struct Program {
        const char* name;
        const char* command;
        size_t pids;
    };

    const Program Programs[] = {
        {"ignores SIGALRM", "sh -c 'trap \"\" ALRM; sleep 20 & echo $!; wait'", 1},
        {"its child outlives it", "sh -c 'sleep 20 & echo $!'", 1},
        {"its children outlive the alarm", "sh -c 'sleep 20 & echo $!; sleep 20 & echo $!; wait'", 2},
    };

    // The old form of the cap, as the twelve places of package 1596 wrote it
    std::string alarm_form(const std::string& command, unsigned seconds) {
        return "perl -e 'alarm " + std::to_string(seconds) + "; exec @ARGV' " + command;   // lint-rules-grep: ok the old form this test runs to show what it leaves
    }

    // The pids a run printed, one a line
    std::vector<pid_t> pids_of(const std::string& out) {
        std::vector<pid_t> pids;
        size_t at = 0;
        while (at < out.size()) {
            const size_t end = out.find('\n', at);
            if (end == std::string::npos) {
                break;   // a line not finished yet
            }
            const std::string line = out.substr(at, end - at);
            at = end + 1;
            if (!line.empty()) {
                pids.push_back(pid_t(std::stol(line)));
            }
        }
        return pids;
    }

    // A shell line run in a process group of the test's own (the group's
    // id is the shell's pid), its standard output into a pipe the test reads
    struct GroupRun {
        pid_t pid = -1;
        int fd = -1;
        std::string out;
        bool ended = false;
        std::chrono::steady_clock::time_point printed{};   // when its pids were all printed
        bool all_printed = false;
    };

    GroupRun start_in_group(const std::string& line) {
        GroupRun r;
        int fds[2];
        if (::pipe(fds) != 0) {
            return r;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
        posix_spawn_file_actions_addclose(&actions, fds[0]);
        posix_spawn_file_actions_addclose(&actions, fds[1]);
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attr, 0);
        std::string sh = "/bin/sh", c = "-c", text = line;
        char* argv[] = {sh.data(), c.data(), text.data(), nullptr};
        const int spawned = ::posix_spawn(&r.pid, sh.c_str(), &actions, &attr, argv, environ);
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attr);
        ::close(fds[1]);
        if (spawned != 0) {
            ::close(fds[0]);
            r.pid = -1;
            return r;
        }
        r.fd = fds[0];
        return r;
    }

    // Reads the runs until each has ended or reached its own deadline:
    // 2 s past the later of `cap_end` and the moment its pids were all
    // printed, or `net_end` while they are not
    void read_runs(std::vector<GroupRun>& runs, const std::vector<size_t>& want, std::chrono::steady_clock::time_point cap_end,
                   std::chrono::steady_clock::time_point net_end) {
        using clock = std::chrono::steady_clock;
        for (;;) {
            const auto now = clock::now();
            std::vector<pollfd> fds;
            std::vector<size_t> which;
            auto next = net_end;
            for (size_t i = 0; i < runs.size(); ++i) {
                GroupRun& r = runs[i];
                if (r.fd < 0 || r.ended) {
                    continue;
                }
                const auto deadline = r.all_printed ? std::max(r.printed, cap_end) + std::chrono::seconds(2) : net_end;
                if (now >= deadline) {
                    continue;
                }
                next = std::min(next, deadline);
                fds.push_back(pollfd{r.fd, POLLIN, 0});
                which.push_back(i);
            }
            if (fds.empty()) {
                return;
            }
            const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count();
            if (::poll(fds.data(), nfds_t(fds.size()), int(std::max<long long>(wait, 1))) <= 0) {
                continue;
            }
            for (size_t k = 0; k < fds.size(); ++k) {
                if (fds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                    GroupRun& r = runs[which[k]];
                    char buf[512];
                    const ssize_t n = ::read(fds[k].fd, buf, sizeof buf);
                    if (n > 0) {
                        r.out.append(buf, size_t(n));
                        if (!r.all_printed && pids_of(r.out).size() >= want[which[k]]) {
                            r.all_printed = true;
                            r.printed = clock::now();
                        }
                    } else if (n == 0) {
                        r.ended = true;
                    }
                }
            }
        }
    }

    // The run's whole group killed and its shell reaped: nothing it started is left
    void end_group(GroupRun& r) {
        if (r.pid > 0) {
            ::kill(-r.pid, SIGKILL);
            int st = 0;
            ::waitpid(r.pid, &st, 0);
        }
        if (r.fd >= 0) {
            ::close(r.fd);
        }
    }

    // Gone: the process does not exist (killed and reaped), waited for on
    // the condition, a net of 15 s
    bool gone(pid_t pid) {
        for (int i = 0; i < 1500; ++i) {
            if (::kill(pid, 0) != 0 && errno == ESRCH) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    // A test's own text for the shell: s with every ' written as '\''
    std::string single_quoted(const std::string& s) {
        std::string out = "'";
        for (char c : s) {
            out += c == '\'' ? std::string("'\\''") : std::string(1, c);
        }
        return out + "'";
    }
}

TEST(CappedRun_Tests, TheCapEndsWhatTheAlarmLeaves) {
    // the old form: all three started at once, each read on its condition
    std::vector<GroupRun> old;
    std::vector<size_t> want;
    const auto t0 = std::chrono::steady_clock::now();
    for (const Program& program : Programs) {
        old.push_back(start_in_group(alarm_form(program.command, 1)));
        want.push_back(program.pids);
    }
    read_runs(old, want, t0 + std::chrono::seconds(1), t0 + std::chrono::seconds(15));
    for (size_t i = 0; i < old.size(); ++i) {
        EXPECT_GT(old[i].pid, 0) << Programs[i].name;
        EXPECT_TRUE(old[i].all_printed) << Programs[i].name << ": its pids not printed within 15 s: " << old[i].out;
        EXPECT_FALSE(old[i].ended) << Programs[i].name << ": the alarm form ended within 2 s past its cap";
        end_group(old[i]);
    }
    // the helper: each ends within its cap and the net, its sleeps gone
    for (const Program& program : Programs) {
        const auto t1 = std::chrono::steady_clock::now();
        const capped_run r = run_capped(program.command, 1);
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
        EXPECT_LT(took, 16.0) << program.name;
        const std::vector<pid_t> pids = pids_of(r.out);
        EXPECT_EQ(pids.size(), program.pids) << program.name << ": " << r.out;
        for (pid_t p : pids) {
            EXPECT_TRUE(gone(p)) << program.name << ": " << p;
        }
        // the child that outlives a program that exited: the program's status, no cap
        if (&program == &Programs[1]) {
            EXPECT_EQ(r.status, 0) << program.name;
            EXPECT_FALSE(r.capped) << program.name;
        } else {
            EXPECT_TRUE(r.capped) << program.name << ": status " << r.status;
        }
    }
}

// The text form a caller puts in a line of its own (a pipeline, a helper
// process's `sh -c "..."`) ends a program that ignores SIGALRM as the run
// does: read until its end, which comes within the cap and the net
TEST(CappedRun_Tests, TheCommandsTextEndsAProgramThatIgnoresTheAlarm) {
    std::vector<GroupRun> run{start_in_group(capped_command(Programs[0].command, 1))};
    ASSERT_GT(run[0].pid, 0);
    const auto t0 = std::chrono::steady_clock::now();
    read_runs(run, {Programs[0].pids}, t0 + std::chrono::seconds(15), t0 + std::chrono::seconds(15));
    EXPECT_TRUE(run[0].ended);
    const std::vector<pid_t> pids = pids_of(run[0].out);
    EXPECT_EQ(pids.size(), 1u) << run[0].out;
    int st = 0;
    ::waitpid(run[0].pid, &st, 0);
    run[0].pid = -1;
    EXPECT_TRUE(WIFEXITED(st) && WEXITSTATUS(st) == 128 + SIGKILL) << st;
    for (pid_t p : pids) {
        EXPECT_TRUE(gone(p)) << p;
    }
    end_group(run[0]);
}

// The test process that called run_capped is killed (here by its program,
// which writes its pid first): the program ends with it, within a second of
// the wrapper's tick and the net, never at its cap of 120 s. The caller is a
// death test's child (the threadsafe style: the test program run again),
// so the killed process is not this one
TEST(CappedRun_Tests, TheProgramEndsWithItsCaller) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const std::string file = (sgcl_test::temp_root() / "capped_caller_killed.pid").string();
    std::remove(file.c_str());
    EXPECT_EXIT(
        {
            // the death test's pipe to gtest closes in the programs started
            // here, else gtest reads it until the last of them ends and the
            // check below sees only what was left after that
            for (int fd = 3; fd < 1024; ++fd) {
                ::fcntl(fd, F_SETFD, FD_CLOEXEC);
            }
            const std::string me = std::to_string(::getpid());
            const capped_run r = run_capped("sh -c " + single_quoted("echo $$ > \"" + file + "\"; kill -KILL " + me + "; exec sleep 100"), 120);
            std::fprintf(stderr, "the caller outlived its kill: status %d\n", r.status);
            std::_Exit(0);
        },
        ::testing::KilledBySignal(SIGKILL), "");
    std::ifstream in(file);
    long pid = 0;
    in >> pid;
    ASSERT_GT(pid, 0) << "the program wrote no pid";
    const bool ended = gone(pid_t(pid));
    EXPECT_TRUE(ended) << "the program " << pid << " outlived its caller by 15 s";
    if (!ended) {
        ::kill(pid_t(pid), SIGKILL);   // nothing left behind
    }
    std::remove(file.c_str());
}
