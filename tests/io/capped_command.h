//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The io tests' starts of a reference program (python3, sysctl, cp, bash,
// zsh, mandoc, getconf, cc, go) under the tests' time cap, the list form of
// tests/common/capped_run.h for io::command (DESIGN 1596, 1604). The
// io::command starts /usr/bin/perl with the wrapper and the cap before the
// program and its arguments; the wrapper runs the program in a process group
// of its own and kills the group at the cap, when the program ends and
// when this process dies. The command is the library's as before: its
// streams, dir and env reach the program through the wrapper, whose exit
// status is the program's (128 + the signal that ended it, 137 at the cap).
// What io::command itself is tested on (exec, pty, limits, the boundaries)
// is the library under test and starts its program directly.
//
// The caps by the kind of work, generous nets and never the assertion
// (RULES section 7, "Under load"): a probe for a program 30 s, one query
// of an oracle 120 s, a build (cc, go build) 600 s.
#pragma once

#if !defined(_WIN32)

#include <tests/common/capped_run.h>
#include <sgcl/io/exec.h>

#include <gtest/gtest.h>

#include <csignal>
#include <string>

namespace io_capped {
    inline constexpr unsigned probe_cap = 30;
    inline constexpr unsigned query_cap = 120;
    inline constexpr unsigned build_cap = 600;

    // `program` with `arguments` under the cap of `seconds`, as an
    // io::command to set up and run as any other
    template<class... Args>
    sgcl::io::command command(unsigned seconds, const sgcl::string& program, const Args&... arguments) {
        sgcl::vector<sgcl::string> words;
        for (const std::string& w : sgcl_test::capped_arguments(seconds)) {
            words.push_back(sgcl::string(w));
        }
        words.push_back(program);
        (words.push_back(sgcl::string(arguments)), ...);
        return sgcl::io::command(sgcl::string(sgcl_test::capped_perl()), std::move(words));
    }

    // The program a capped command starts, from its words: the wrapper's
    // path, the `--set NAME=value` pairs of capped_arguments' variables
    // form, the cap, then the program; "?" when the words hold none
    inline std::string program_of(const sgcl::io::command& c) {
        size_t at = 1;   // past the wrapper's path
        while (at + 1 < c.args.size() && c.args[at].as_string_view() == "--set") {
            at += 2;
        }
        at += 1;   // past the cap
        return at < c.args.size() ? std::string(c.args[at].as_string_view()) : std::string("?");
    }

    // Whether the cap ended the command, once waited for: a dropped query,
    // which fails the test (ADD_FAILURE with the program and its cap) and
    // is never read as the program's answer
    inline bool dropped(const sgcl::io::command& c, unsigned seconds) {
        const bool capped = c.state && c.state->exit_code() == 128 + SIGKILL;   // the wrapper's status at the cap
        if (capped) {
            ADD_FAILURE() << "a dropped query: " << program_of(c) << " past its cap of " << seconds << " s";
        }
        return capped;
    }
}

#endif
