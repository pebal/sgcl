//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// A case of a helper program run as a child with a deadline: the cases of
// the engine that hang or end a process (tests_core, core/engine_exit.cpp)
// and the engine images (tests_core_images, core/images/engine_images.cpp)
#include <tests/common/capped_run.h>
#include <tests/common/sanitizer_slowdown.h>

#include <gtest/gtest.h>

#include <cerrno>
#include <cmath>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace child_case {
    struct CaseRun {
        bool clean = false;   // ended by itself with 0
        std::string how;      // otherwise: a signal, a status, a hang
        std::string err;      // what it wrote to stderr
    };

    // The child `program` with stdout to /dev/null and stderr into a pipe,
    // read until it closes; ended after `seconds` (times the sanitizer's
    // slowdown). It runs under the tests' time cap (tests/common/capped_run.h,
    // its list form; DESIGN 1604): the wrapper starts it in a process group
    // of its own and kills that group at the cap, so what the case forked
    // goes with it, and when the case ends, and the wrapper ends it when
    // this process dies. The wrapper's status is the case's: its exit code,
    // 128 + the signal that ended it, 137 at the cap (a case's own exit
    // code above 128 would read as a signal; none has one)
    inline CaseRun run_case(const char* argument, int seconds, const char* program) {
        CaseRun run;
        int pipe_fd[2];
        if (::pipe(pipe_fd) != 0) {
            run.how = "pipe";
            return run;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, pipe_fd[1], 2);
        posix_spawn_file_actions_addclose(&actions, pipe_fd[0]);
        posix_spawn_file_actions_addclose(&actions, pipe_fd[1]);
        // the case's limit times the sanitizer's slowdown, in whole seconds
        // up: a net for a hung case, never a measure (RULES, tests under load)
        const unsigned cap = unsigned(std::ceil(seconds * sanitizer::slowdown));
        std::vector<std::string> words{sgcl_test::capped_perl()};
        for (const std::string& w : sgcl_test::capped_arguments(cap)) {
            words.push_back(w);
        }
        words.push_back(program);
        words.push_back(argument);
        std::vector<char*> argv;
        for (std::string& w : words) {
            argv.push_back(w.data());
        }
        argv.push_back(nullptr);
        pid_t pid = 0;
        const int spawned = ::posix_spawn(&pid, words[0].c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(pipe_fd[1]);
        if (spawned != 0) {
            ::close(pipe_fd[0]);
            run.how = "posix_spawn: " + std::to_string(spawned);
            return run;
        }
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(pipe_fd[0], buf, sizeof buf);
            if (n > 0) {
                run.err.append(buf, size_t(n));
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
            run.how = "hung, killed after " + std::to_string(seconds) + " s";
        } else if (code > 128) {
            run.how = "signal " + std::to_string(code - 128);
        } else if (code == 126 || code == 127) {
            run.how = "not started: exit " + std::to_string(code);
        } else if (code != 0) {
            run.how = "exit " + std::to_string(code);
        } else {
            run.clean = true;
        }
        return run;
    }

    // `runs` children of the case, each ending by itself with 0 within
    // `seconds`, with the line it must write on stderr
    inline void expect_clean_runs(const char* which, const char* line, int runs, int seconds, const char* program) {
        int failed = 0;
        std::string first;
        for (int i = 0; i < runs; ++i) {
            const CaseRun run = run_case(which, seconds, program);
            bool ok = run.clean && run.err.find(line) != std::string::npos;
            if (!ok) {
                ++failed;
                if (first.empty()) {
                    first = "run " + std::to_string(i) + " (" + (run.how.empty() ? "clean exit" : run.how) + "):\n" + run.err;
                }
            }
        }
        EXPECT_EQ(failed, 0) << which << ": " << failed << " of " << runs << " runs failed; the first:\n" << first;
    }
}
