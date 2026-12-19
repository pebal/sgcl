//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The forms of the tests' capped run (tests/common/capped_run.h, DESIGN
// 1596) the places that capped with perl's alarm need: the statuses and the
// two streams, a run in a directory, a run fed through a pipe (under the
// cap too), both at once, a run whose output goes to a file, the command's
// text inside a line of the caller's, a cap of 0 s, a wrapper that cannot
// fork (126), and the wrapper told to stop or left by its parent. What the cap ends against the alarm it replaced:
// capped_run.cpp. The nets of 15 s stand for a loaded machine (RULES
// section 7 "Under load"), below the 20 s of a run the cap does not end.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {
    using sgcl_test::capped_command;
    using sgcl_test::capped_run;
    using sgcl_test::run_capped;

    double seconds_since(std::chrono::steady_clock::time_point t0) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }

    bool gone(pid_t pid) {
        for (int i = 0; i < 1500; ++i) {
            if (::kill(pid, 0) != 0 && errno == ESRCH) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    std::string slurp(const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // This program run again through the list form (capped_perl(), the
    // words, this program, the test that prints its probe variables),
    // `extra` added to this process's environment (the gtest variables of
    // sharding and output left out): the lines it printed that start
    // "probe ", and the wrapper's exit status
    std::string probe_lines(const std::vector<std::string>& words, const std::vector<std::string>& extra, int& status) {
        std::vector<std::string> args{sgcl_test::capped_perl()};
        args.insert(args.end(), words.begin(), words.end());
        args.push_back(::testing::internal::GetArgvs()[0]);
        args.push_back("--gtest_filter=CappedRunForms_Tests.PrintsItsProbeVariables");
        std::vector<std::string> env;
        for (char** e = environ; *e; ++e) {
            if (std::strncmp(*e, "GTEST_", 6) != 0) {
                env.emplace_back(*e);
            }
        }
        env.push_back("SGCL_TEST_PRINT_PROBE=1");
        env.insert(env.end(), extra.begin(), extra.end());
        std::vector<char*> argv, envp;
        for (std::string& a : args) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        for (std::string& e : env) {
            envp.push_back(e.data());
        }
        envp.push_back(nullptr);
        int fds[2];
        status = -1;
        if (::pipe(fds) != 0) {
            return std::string();
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
        posix_spawn_file_actions_addclose(&actions, fds[0]);
        posix_spawn_file_actions_addclose(&actions, fds[1]);
        pid_t pid = 0;
        const int spawned = ::posix_spawn(&pid, args[0].c_str(), &actions, nullptr, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&actions);
        ::close(fds[1]);
        std::string out;
        if (spawned == 0) {
            char buf[512];
            ssize_t n;
            while ((n = ::read(fds[0], buf, sizeof buf)) > 0 || (n < 0 && errno == EINTR)) {
                if (n > 0) {
                    out.append(buf, size_t(n));
                }
            }
            int st = 0;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {
            }
            status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        }
        ::close(fds[0]);
        std::string lines;
        size_t at = 0;
        while (at < out.size()) {
            size_t end = out.find('\n', at);
            end = end == std::string::npos ? out.size() : end + 1;
            if (out.compare(at, 6, "probe ") == 0) {
                lines.append(out, at, end - at);
            }
            at = end;
        }
        return lines;
    }

    // A line's output to its end through popen, and its exit status
    std::string read_line_of(const std::string& line, int& status) {
        std::string out;
        FILE* p = ::popen(line.c_str(), "r");
        if (!p) {
            status = -1;
            return out;
        }
        char buf[512];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
            out.append(buf, n);
        }
        status = ::pclose(p);
        return out;
    }
}

// The program's status, its two streams apart or merged; a signal as 128 + it;
// a program that cannot be started 127 with the wrapper's words; a program
// that ends at once is not capped
TEST(CappedRunForms_Tests, StatusesAndStreams) {
    const capped_run a = run_capped("sh -c 'echo out; echo err >&2; exit 3'", 10);
    EXPECT_EQ(a.out, "out\n");
    EXPECT_EQ(a.err, "err\n");
    EXPECT_EQ(a.status, 3);
    EXPECT_FALSE(a.capped);
    const capped_run b = run_capped("sh -c 'echo out; echo err >&2'", 10, {.merge_err = true});
    EXPECT_NE(b.out.find("out\n"), std::string::npos) << b.out;
    EXPECT_NE(b.out.find("err\n"), std::string::npos) << b.out;
    EXPECT_TRUE(b.err.empty());
    EXPECT_EQ(b.status, 0);
    const capped_run c = run_capped("sh -c 'kill -TERM $$'", 10);
    EXPECT_EQ(c.status, 128 + SIGTERM);
    EXPECT_FALSE(c.capped);
    const capped_run d = run_capped("'" + (sgcl_test::temp_root() / "no-such-program").string() + "'", 10);
    EXPECT_EQ(d.status, 127);
    EXPECT_NE(d.err.find("cannot start"), std::string::npos) << d.err;
    const capped_run e = run_capped("true", 10);
    EXPECT_EQ(e.status, 0);
    EXPECT_TRUE(e.out.empty());
}

// In a directory: the program starts there, a directory whose name holds a
// quote and a space included; a directory that is not there fails the
// shell's `cd`, never runs the program elsewhere
TEST(CappedRunForms_Tests, InADirectory) {
    sgcl_test::TempDir dir("capped dir's");
    const capped_run r = run_capped("sh -c 'echo here > made.txt; pwd -P'", 10, {.dir = dir.path()});
    EXPECT_EQ(r.status, 0) << r.err;
    EXPECT_EQ(slurp(dir.path() / "made.txt"), "here\n");
    EXPECT_EQ(r.out, std::filesystem::canonical(dir.path()).string() + "\n");
    const capped_run missing = run_capped("sh -c 'echo ran'", 10, {.dir = dir.path() / "none"});
    EXPECT_NE(missing.status, 0);
    EXPECT_TRUE(missing.out.empty()) << missing.out;
}

// Fed through a pipe: the input's output is the program's standard input;
// the input is under the cap too, so an input that does not end ends there
TEST(CappedRunForms_Tests, FedThroughAPipe) {
    const capped_run r = run_capped("wc -l", 10, {.input = "printf 'a\\nb\\n'"});
    EXPECT_EQ(r.status, 0) << r.err;
    EXPECT_EQ(std::stoi(r.out), 2) << r.out;
    const auto t0 = std::chrono::steady_clock::now();
    const capped_run slow = run_capped("cat", 1, {.input = "printf 'x\\n'; sleep 20"});
    EXPECT_LT(seconds_since(t0), 16.0);
    EXPECT_TRUE(slow.capped) << slow.status;
    EXPECT_EQ(slow.out, "x\n");
}

// Output into a file by the command's own redirection: the file gets it,
// the run's out nothing
TEST(CappedRunForms_Tests, OutputIntoAFile) {
    sgcl_test::TempDir dir("capped-out");
    const std::filesystem::path file = dir.path() / "o.txt";
    const capped_run r = run_capped("sh -c 'echo to-file' > '" + file.string() + "'", 10);
    EXPECT_EQ(r.status, 0) << r.err;
    EXPECT_TRUE(r.out.empty()) << r.out;
    EXPECT_EQ(slurp(file), "to-file\n");
}

// In a directory and fed through a pipe at once: the program reads its
// input and writes into the directory
TEST(CappedRunForms_Tests, InADirectoryFedThroughAPipe) {
    sgcl_test::TempDir dir("capped-dir-input");
    const capped_run r = run_capped("sh -c 'cat > got.txt'", 10, {.dir = dir.path(), .input = "printf 'in\\n'"});
    EXPECT_EQ(r.status, 0) << r.err;
    EXPECT_EQ(slurp(dir.path() / "got.txt"), "in\n");
}

// The command's text inside a line of the caller's: fed by a pipe, its
// output into a file, and in a `sh -c "..."` (a helper process's form):
// the wrapper's text holds no double quote and no `$`, its path in single
// quotes, so it stands there as it is; the command's own quotes, a word
// with a space and a `$` the outer shell leaves to the inner one (`\$v`)
// reach the program as the inner shell reads them
TEST(CappedRunForms_Tests, TheTextInALineOfTheCallers) {
    int st = 0;
    EXPECT_EQ(read_line_of("printf 'q\\n' | " + capped_command("cat", 10), st), "q\n");
    EXPECT_EQ(st, 0);
    sgcl_test::TempDir dir("capped-line");
    const std::string log = (dir.path() / "log").string();
    (void)read_line_of("sh -c \"(printf 'r\\n') | " + capped_command("cat", 10) + " > '" + log + "' 2>&1\"", st);
    EXPECT_EQ(st, 0);
    EXPECT_EQ(slurp(log), "r\n");
    const std::string added = capped_command("", 10);   // the wrapper's own text
    EXPECT_EQ(added.find_first_of("\"$"), std::string::npos) << added;
    EXPECT_EQ(read_line_of("sh -c \"v=got; " + capped_command("printf '%s|%s\\n' 'a b' \\\"\\$v\\\"", 10) + "\"", st), "a b|got\n");
    EXPECT_EQ(st, 0);
}

// A wrapper that cannot fork (the user's process limit set to 1 in its
// shell, which then execs it): status 126, the program never started
TEST(CappedRunForms_Tests, AWrapperThatCannotFork) {
    int st = 0;
    const std::string out = read_line_of("ulimit -u 1; exec " + capped_command("echo started", 10), st);
    EXPECT_TRUE(WIFEXITED(st) && WEXITSTATUS(st) == 126) << st;
    EXPECT_TRUE(out.empty()) << out;
}

// A cap of 0 s ends the program at once
TEST(CappedRunForms_Tests, ACapOfZero) {
    const auto t0 = std::chrono::steady_clock::now();
    const capped_run r = run_capped("sleep 20", 0);
    EXPECT_TRUE(r.capped) << r.status;
    EXPECT_LT(seconds_since(t0), 16.0);
}

// The wrapper told to stop (SIGTERM, as a test's helper process is
// stopped) kills the program and ends with 128 + 15; a wrapper whose parent
// is gone kills the program within a second of its tick (RULES section 14,
// pitfall 29: a helper process ends with its parent)
TEST(CappedRunForms_Tests, StoppedOrLeftByItsParent) {
    {
        // `echo $$; exec`: the first line is the wrapper's pid, the second the program's
        FILE* p = ::popen(("echo $$; exec " + capped_command("sh -c 'echo $$; exec sleep 20'", 60)).c_str(), "r");
        ASSERT_TRUE(p);
        char line[64];
        ASSERT_TRUE(std::fgets(line, sizeof line, p));
        const pid_t wrapper = pid_t(std::atol(line));
        ASSERT_TRUE(std::fgets(line, sizeof line, p));
        const pid_t program = pid_t(std::atol(line));
        const auto t0 = std::chrono::steady_clock::now();
        ::kill(wrapper, SIGTERM);
        while (std::fgets(line, sizeof line, p)) {
        }
        const int st = ::pclose(p);
        EXPECT_LT(seconds_since(t0), 16.0);
        EXPECT_TRUE(WIFEXITED(st) && WEXITSTATUS(st) == 128 + SIGTERM) << st;
        EXPECT_TRUE(gone(program)) << program;
    }
    {
        // the wrapper started in the background of a subshell that exits:
        // its parent is gone at once; the pipe ends when the program does
        const auto t0 = std::chrono::steady_clock::now();
        int st = 0;
        const std::string out = read_line_of("(" + capped_command("sh -c 'echo $$; exec sleep 20'", 60) + " &)", st);
        EXPECT_LT(seconds_since(t0), 16.0);
        ASSERT_FALSE(out.empty());
        EXPECT_TRUE(gone(pid_t(std::stol(out)))) << out;
    }
}

// Run by the variables' tests in a child (SGCL_TEST_PRINT_PROBE set;
// skipped otherwise): the probe variables as the program sees them
TEST(CappedRunForms_Tests, PrintsItsProbeVariables) {
    if (!std::getenv("SGCL_TEST_PRINT_PROBE")) {
        GTEST_SKIP() << "prints only in the child of CappedRunForms_Tests.VariablesForTheProgram";
    }
    for (const char* name : {"DYLD_SGCL_PROBE", "SGCL_PROBE_QUOTED"}) {
        const char* v = std::getenv(name);
        std::printf("probe %s=%s\n", name, v ? v : "(unset)");
    }
    std::fflush(stdout);
}

// capped_arguments(seconds, variables): a variable set for the program
// after the wrapper's start reaches it, a DYLD_* one too, and a value that
// a shell would read otherwise (a space, quotes, a dollar sign) unchanged.
// The control: the same DYLD_* variable in the wrapper's own environment
// does not reach the program on macOS, whose loader drops it from a
// protected binary's (/usr/bin/perl) environment, the reason for the form;
// where a system keeps it, the control is skipped and counted
TEST(CappedRunForms_Tests, VariablesForTheProgram) {
    const std::string quoted = "a b 'c' \"d\" $HOME `x` \\ =e";
    int status = 0;
    const std::string through = probe_lines(sgcl_test::capped_arguments(60, {"DYLD_SGCL_PROBE=through the form", "SGCL_PROBE_QUOTED=" + quoted}), {}, status);
    EXPECT_EQ(status, 0);
    EXPECT_EQ(through, "probe DYLD_SGCL_PROBE=through the form\nprobe SGCL_PROBE_QUOTED=" + quoted + "\n");
    // the form's variable over one the wrapper's environment holds
    const std::string over = probe_lines(sgcl_test::capped_arguments(60, {"SGCL_PROBE_QUOTED=set"}), {"SGCL_PROBE_QUOTED=inherited"}, status);
    EXPECT_EQ(status, 0);
    EXPECT_NE(over.find("probe SGCL_PROBE_QUOTED=set\n"), std::string::npos) << over;
    // no variables: the list form of before, unchanged
    const std::string plain = probe_lines(sgcl_test::capped_arguments(60), {"SGCL_PROBE_QUOTED=" + quoted}, status);
    EXPECT_EQ(status, 0);
    EXPECT_NE(plain.find("probe SGCL_PROBE_QUOTED=" + quoted + "\n"), std::string::npos) << plain;
    // the control
    const std::string control = probe_lines(sgcl_test::capped_arguments(60), {"DYLD_SGCL_PROBE=through the environment"}, status);
    EXPECT_EQ(status, 0);
    ASSERT_NE(control.find("probe DYLD_SGCL_PROBE="), std::string::npos) << control;
    if (control.find("probe DYLD_SGCL_PROBE=through the environment\n") != std::string::npos) {
        std::printf("[ variables: controls skipped 1 (this system keeps DYLD_* in /usr/bin/perl's environment) ]\n");
        GTEST_SKIP() << "this system keeps DYLD_* through the wrapper's environment: the control shows nothing here";
    }
    EXPECT_NE(control.find("probe DYLD_SGCL_PROBE=(unset)\n"), std::string::npos) << control;
}
