//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program of the tests run under a time cap (RULES section 7: every query
// to an oracle has one; DESIGN 808, 1591, 1596), one helper for every
// module. The program runs in a process group of its own; at the cap that
// group is killed with SIGKILL, which no program can catch or ignore, so
// the cap ends what perl's `alarm N; exec @ARGV` did not: a program that
// takes SIGALRM and goes on (a Go program, a shell that ignores it), and
// the processes it started, which held the test's pipe open after the
// alarm had ended their parent. When the program ends by itself, what it
// left running in its group is killed too, so a child that outlives the
// program neither holds the pipe nor stays behind (RULES section 14,
// pitfall 29); and when the wrapper is told to stop (SIGTERM, SIGINT,
// SIGHUP) or its parent dies, it kills the group first. run_capped's shell
// execs the wrapper, so the wrapper's parent is the test process itself: a
// test that is killed or crashes takes the program with it within a second.
// A capped_command in a line of the caller's follows the death of the
// shell that runs the line, and that shell's parent is the caller's to
// arrange (`exec` before the wrapper, as run_capped does).
//
// POSIX only: popen, the wait status macros, perl. A file of the tests that
// a Windows build compiles includes this header and runs its program
// behind `#if !defined(_WIN32)`; the header refuses a Windows build.
//
//     auto r = sgcl_test::run_capped("'" + uconv + "' -x '" + rule + "' '" + file + "'", 10);
//     if (r.capped) ++dropped;                      // a dropped query, counted and printed
//     else if (r.status == 0) compare(r.out);
//     sgcl_test::run_capped("zip -q -P secret c.zip a.txt", 60, {.dir = dir});    // in a directory
//     sgcl_test::run_capped("openssl s_client -connect " + a, 15,
//                           {.input = "printf 'hello\\n'; sleep 2", .merge_err = true});   // fed by a pipe
//     sgcl_test::run_capped("tool -o x > '" + out + "'", 60);     // its output into a file
//     "(sleep 1; printf 'x\\n') | " + sgcl_test::capped_command("openssl s_server ...", 20) + " > log"
//     io::command c(sgcl::string(sgcl_test::capped_perl()), {wrapper words..., program, arguments...});
//
// The wrapper is a perl program of this file, written once per process
// into its temporary directory (tests/common/temp_dir.h) and run as `perl
// <file> <seconds> <program> <arguments>`. The text it adds to a command
// holds no double quote and no `$`, the wrapper's path in single quotes:
// it stands inside a `sh -c "..."` as it is, never inside a single-quoted
// line. A caller that starts the program itself with a list of arguments
// (io::command) starts capped_perl() with capped_arguments(seconds) before
// the program and its arguments; it stops the run by SIGTERM to the
// wrapper, never SIGKILL, which no wrapper outlives to kill the group.
// capped_arguments(seconds, {"NAME=value", ...}) also sets variables for
// the program alone, after the wrapper's start: a protected binary's
// loader (/usr/bin/perl on macOS) drops DYLD_* from its environment, so a
// variable meant for the program cannot ride the wrapper's own (DESIGN
// 1604); it sets nothing the wrapper itself would need.
// Its exit status is the program's, 128 + the
// signal that ended the program, 137 (128 + SIGKILL) when the cap ended it,
// 126 when it could not fork and 127 when the program could not be
// started; 129 when its parent died (no one reads it). A program that
// SIGKILL ended otherwise also reads as capped.
//
// What it cannot do: a process that leaves the group (setsid, setpgid: a
// daemon) is not followed (tools/run_capped.py, which follows every
// descendant, is the tools' wrapper, not the tests'); a process in an
// uninterruptible wait ends when the wait does. The command of
// capped_command and run_capped is one simple command, its words and its
// redirections: `a | b` or `a && b` caps `a` alone (the pipeline forms are
// options.input and a capped_command inside the caller's line).
#pragma once

#if defined(_WIN32)
#error "tests/common/capped_run.h is POSIX-only: include it and run its programs behind #if !defined(_WIN32)"
#endif

#include <tests/common/temp_dir.h>

#include <sys/wait.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace sgcl_test {
    namespace capped_detail {
        // A word for the shell: in single quotes, a quote inside as '\''
        inline std::string quoted(const std::string& s) {
            std::string out = "'";
            for (char c : s) {
                if (c == '\'') {
                    out += "'\\''";
                } else {
                    out += c;
                }
            }
            return out + "'";
        }

        // The wrapper. It forks; the child makes a group of its own and
        // execs the program (no shell between: the caller's shell split
        // the words); the parent makes the same group (both sides, so it
        // exists before either signals) and waits. A timer wakes it once a
        // second at most, to kill the group at the cap or when its parent
        // is gone (adopted by pid 1); SIGTERM, SIGINT and SIGHUP kill the
        // group too. perl's waitpid takes the handler's interruption and
        // waits again, so the wait returns once the group is dead. After
        // the program ends, the group is killed once more: what the
        // program left running in it ends with it. The group's id is the
        // program's pid, reaped by then; a new group of that id in the
        // instant between would take the signal, which pids handed out in
        // order make next to impossible
        inline constexpr const char* Wrapper =
            "use strict;\n"
            "use POSIX ();\n"
            "use Time::HiRes ();\n"
            "while (@ARGV >= 2 && $ARGV[0] eq '--set') {\n"
            "    shift @ARGV;\n"
            "    my ($name, $value) = split /=/, shift(@ARGV), 2;\n"
            "    $ENV{$name} = defined $value ? $value : '';\n"
            "}\n"
            "my $cap = shift @ARGV;\n"
            "my $deadline = Time::HiRes::time() + $cap;\n"
            "my $p = fork;\n"
            "exit 126 unless defined $p;\n"
            "if (!$p) {\n"
            "    setpgrp(0, 0);\n"
            "    { no warnings; exec { $ARGV[0] } @ARGV; }\n"
            "    print STDERR \"capped run: cannot start $ARGV[0]: $!\\n\";\n"
            "    POSIX::_exit(127);\n"
            "}\n"
            "setpgrp($p, $p);\n"
            "my ($capped, $signal) = (0, 0);\n"
            "sub tick {\n"
            "    my $left = $deadline - Time::HiRes::time();\n"
            "    Time::HiRes::alarm($left <= 0 ? 0.001 : $left < 1 ? $left : 1);\n"
            "}\n"
            "$SIG{ALRM} = sub {\n"
            "    if (Time::HiRes::time() >= $deadline) { $capped = 1; kill 'KILL', -$p; }\n"
            "    elsif (getppid() == 1) { $signal = 1; kill 'KILL', -$p; }\n"
            "    else { tick(); }\n"
            "};\n"
            "for my $s (['TERM', 15], ['INT', 2], ['HUP', 1]) {\n"
            "    my $n = $s->[1];\n"
            "    $SIG{$s->[0]} = sub { $signal = $n; kill 'KILL', -$p; };\n"
            "}\n"
            "tick();\n"
            "my $r;\n"
            "do { $r = waitpid($p, 0) } until $r == $p || $r == -1;\n"
            "my $st = $?;\n"
            "alarm 0;\n"
            "kill 'KILL', -$p;\n"
            "exit 137 if $capped;\n"
            "exit 128 + $signal if $signal;\n"
            "exit(($st & 127) ? 128 + ($st & 127) : $st >> 8);\n";

        // The wrapper's file, written at the first use (a static's
        // initialisation: once, whatever the threads)
        inline const std::string& wrapper_path() {
            static const std::string path = [] {
                const std::filesystem::path p = scratch_dir("capped") / "capped.pl";
                std::ofstream(p, std::ios::binary) << Wrapper;
                return p.string();
            }();
            return path;
        }

        // A file for one run's standard error
        inline std::filesystem::path err_path() {
            static const std::filesystem::path dir = scratch_dir("capped_err");
            static std::atomic<unsigned> runs{0};
            return dir / ("stderr_" + std::to_string(runs.fetch_add(1, std::memory_order_relaxed)));
        }
    }

    // The command's text under the cap, for a shell line of the caller's
    // (a pipeline, a redirection, a `sh -c "..."` a helper process runs):
    // `perl <the wrapper> <seconds> <command>`. A redirection after it
    // applies to the wrapper and so to the program; a pipe into it feeds
    // the program
    inline std::string capped_command(const std::string& command, unsigned seconds) {
        return "perl " + capped_detail::quoted(capped_detail::wrapper_path()) + " " + std::to_string(seconds) + " " + command;
    }

    // The same for a caller that starts the program itself with a list of
    // arguments (io::command): the program to start, then these arguments
    // before the capped program and its own
    inline const char* capped_perl() noexcept {
        return "/usr/bin/perl";
    }

    inline std::vector<std::string> capped_arguments(unsigned seconds) {
        return {capped_detail::wrapper_path(), std::to_string(seconds)};
    }

    // The same, with variables set for the program alone: each word of
    // `variables` is `NAME=value`, put into the environment by the wrapper
    // after its own start and before it execs the program. A protected
    // binary's loader (/usr/bin/perl on macOS, under System Integrity
    // Protection) drops every DYLD_* variable from its environment, so a
    // variable meant for the program (DYLD_INSERT_LIBRARIES) cannot ride
    // the wrapper's own environment, an io::command's env or posix_spawn's;
    // given here, it reaches the program unchanged (a word of the list, no
    // shell between: a space, a quote or a `$` stays as it is). It does not
    // set a variable for the wrapper itself (perl's own, PERL5LIB): those
    // stay the wrapper's environment's. The list form only: the text form
    // of capped_command has none
    inline std::vector<std::string> capped_arguments(unsigned seconds, const std::vector<std::string>& variables) {
        std::vector<std::string> words{capped_detail::wrapper_path()};
        for (const std::string& v : variables) {
            words.push_back("--set");
            words.push_back(v);
        }
        words.push_back(std::to_string(seconds));
        return words;
    }

    // A program run under the cap: its standard output, its standard error
    // (apart, or in `out` with merge_err), its exit status (0 when it
    // succeeded; -1 when no shell could be started) and whether the cap
    // ended it, which the test counts and prints as a dropped query, never
    // as a pass or as the reference's answer (RULES section 7)
    struct capped_run {
        std::string out;
        std::string err;
        int status = -1;
        bool capped = false;
    };

    // Where and how the program runs: in `dir` (the shell changes into it
    // first; empty, the test's own); fed by `input`, a shell command whose
    // output becomes the program's standard input, under the same cap and in
    // the same group (`printf 'hello\n'; sleep 2`; empty, the test's own
    // standard input); its standard error into `out` with merge_err (as
    // `2>&1`), else into `err`
    struct capped_options {
        std::filesystem::path dir;
        std::string input;
        bool merge_err = false;
    };

    inline capped_run run_capped(const std::string& command, unsigned seconds = 120, const capped_options& options = {}) {
        capped_run r;
        std::string line;
        if (!options.dir.empty()) {
            line = "cd " + capped_detail::quoted(options.dir.string()) + " && ";
        }
        // exec: the shell becomes the wrapper, whose parent is then this
        // process, so the wrapper sees this process die
        if (options.input.empty()) {
            line += "exec " + capped_command(command, seconds);
        } else {
            line += "exec " + capped_command("/bin/sh -c " + capped_detail::quoted("(" + options.input + ") | " + command), seconds);
        }
        const std::filesystem::path err = options.merge_err ? std::filesystem::path() : capped_detail::err_path();
        line += options.merge_err ? " 2>&1" : " 2>" + capped_detail::quoted(err.string());
        FILE* p = ::popen(line.c_str(), "r");
        if (!p) {
            return r;
        }
        char buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
            r.out.append(buf, n);
        }
        const int st = ::pclose(p);
        r.status = st == -1 ? -1 : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
        r.capped = r.status == 128 + SIGKILL;   // the wrapper's status when the cap ended the program
        if (!options.merge_err) {
            std::ifstream e(err, std::ios::binary);
            r.err.assign(std::istreambuf_iterator<char>(e), std::istreambuf_iterator<char>());
            e.close();
            std::error_code ec;
            std::filesystem::remove(err, ec);
        }
        return r;
    }
}
