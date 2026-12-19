//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Every program the tests of net start runs under the time cap of
// tests/common/capped_run.h (RULES section 7: every query to an oracle has
// one, and the dropped ones are counted; DESIGN 1596, 1603). These are the
// forms the net tests share, so that a wrapper several tests call is capped
// once, here:
//
// - run_line: a line of the shell (a pipeline, `&&`, a redirection, `cd`)
//   under the cap, `/bin/sh -c '<line>'` run by the helper, so the shell
//   and everything it starts are one group the cap kills;
// - output_of, status_of: its standard output, or its exit status; a run
//   the cap ended is a dropped query: it fails the test with "a dropped
//   query: <program> past its cap of N s" and its output is never read as
//   the reference's answer;
// - have_tool: a probe, `command -v <tool>` under the probe's cap;
// - capped_list and capped: the list form for io::command, the wrapper
//   capped_perl() as the program, then the cap's arguments, the program and
//   its own; a run the cap ended exits with 137. Such a command is stopped
//   by SIGTERM to the wrapper (process.signal(SIGTERM)), never by kill(),
//   whose SIGKILL no wrapper outlives to kill the group;
// - helper_process (tests/net/helper_process.h) takes its cap the same way.
//
// The caps are nets, generous and never the assertion: a test that waits
// on a program waits on a condition (its line, its port, its exit), and
// the cap only ends a program that hangs, which the old starts waited for
// as long as it hung:
//
//   ProbeCap  30 s  a probe: `command -v`, a version line, a python import
//   QueryCap 120 s  one query or conversation of a reference: a client run,
//                   a script, a conversion
//   BuildCap 300 s  a build of a test's own program (`go build`, `cc`), cold
//                   caches and a loaded machine included
//   ServeCap 300 s  a program that serves while its test runs (a server, an
//                   agent, a daemon), stopped by the test at its end
//
// POSIX only, as tests/common/capped_run.h is.
#pragma once

#include <tests/common/capped_run.h>

#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/exec.h>

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace test_helpers {
    inline constexpr unsigned ProbeCap = 30;
    inline constexpr unsigned QueryCap = 120;
    inline constexpr unsigned BuildCap = 300;
    inline constexpr unsigned ServeCap = 300;

    // The program a line starts, for a message: its first word without its
    // quotes and directories
    inline std::string program_of(const std::string& line) {
        size_t i = line.find_first_not_of(' ');
        if (i == std::string::npos) {
            return line;
        }
        std::string word;
        if (line[i] == '\'' || line[i] == '"') {
            const char q = line[i];
            const size_t end = line.find(q, i + 1);
            word = line.substr(i + 1, end == std::string::npos ? std::string::npos : end - i - 1);
        } else {
            const size_t end = line.find(' ', i);
            word = line.substr(i, end == std::string::npos ? std::string::npos : end - i);
        }
        const size_t slash = word.rfind('/');
        return slash == std::string::npos ? word : word.substr(slash + 1);
    }

    // The message of a dropped query
    inline std::string dropped_query(const std::string& program, unsigned seconds) {
        return "a dropped query: " + program + " past its cap of " + std::to_string(seconds) + " s";
    }

    // A line of the shell under the cap of `seconds`
    inline sgcl_test::capped_run run_line(const std::string& line, unsigned seconds, bool merge_err = false) {
        return sgcl_test::run_capped("/bin/sh -c " + sgcl_test::capped_detail::quoted(line), seconds, {.merge_err = merge_err});
    }

    // Whether the cap ended the run: a failure of the test, printed, never a
    // pass by silence
    inline bool dropped(const sgcl_test::capped_run& r, const std::string& line, unsigned seconds) {
        if (r.capped) {
            ADD_FAILURE() << dropped_query(program_of(line), seconds);
        }
        return r.capped;
    }

    // The standard output of a line under the cap; "" when the cap ended it
    inline std::string output_of(const std::string& line, unsigned seconds = QueryCap, bool merge_err = false) {
        sgcl_test::capped_run r = run_line(line, seconds, merge_err);
        return dropped(r, line, seconds) ? std::string() : std::move(r.out);
    }

    // The same, its exit status in *status (as status_of gives it)
    inline std::string output_and_status(const std::string& line, unsigned seconds, int* status) {
        sgcl_test::capped_run r = run_line(line, seconds);
        if (status) {
            *status = r.status;
        }
        return dropped(r, line, seconds) ? std::string() : std::move(r.out);
    }

    // The exit status of a line under the cap (0 when it succeeded; 137 when
    // the cap ended it, a failure as above)
    inline int status_of(const std::string& line, unsigned seconds = QueryCap) {
        const sgcl_test::capped_run r = run_line(line, seconds);
        dropped(r, line, seconds);
        return r.status;
    }

    // Whether the shell finds the tool: a probe under its cap
    inline bool have_tool(const std::string& tool) {
        return status_of("command -v " + sgcl_test::capped_detail::quoted(tool) + " > /dev/null 2>&1", ProbeCap) == 0;
    }

    // io::command's arguments for `program args...` under the cap; the
    // command's program is sgcl_test::capped_perl()
    inline sgcl::vector<sgcl::string> capped_list(unsigned seconds, const std::string& program, const sgcl::vector<sgcl::string>& args = {}) {
        sgcl::vector<sgcl::string> all;
        for (const std::string& w : sgcl_test::capped_arguments(seconds)) {
            all.push_back(sgcl::string(w));
        }
        all.push_back(sgcl::string(program));
        for (const sgcl::string& a : args) {
            all.push_back(a);
        }
        return all;
    }

    // The command of `program args...` under the cap of `seconds`
    inline sgcl::io::command capped(unsigned seconds, const std::string& program, const sgcl::vector<sgcl::string>& args = {}) {
        return sgcl::io::command(sgcl::string(sgcl_test::capped_perl()), capped_list(seconds, program, args));
    }

    // Whether the cap ended a command of capped() once waited for: a failure
    // of the test, printed (its program and seconds read from its arguments)
    inline bool dropped(const sgcl::io::command& c) {
        const bool capped_run = c.state && c.state->exit_code() == 128 + 9;
        if (capped_run && c.args.size() >= 3) {
            ADD_FAILURE() << dropped_query(program_of(std::string(c.args[2].as_string_view())), unsigned(std::stoul(std::string(c.args[1].as_string_view()))));
        }
        return capped_run;
    }

    // output() and combined_output() of a command of capped(): a run the cap
    // ended fails the test, and its result is the error of a program that
    // exited with 137, never an answer
    inline sgcl::expected<sgcl::string, sgcl::io::error> output_of(sgcl::io::command& c) {
        auto r = c.output();
        dropped(c);
        return r;
    }

    inline sgcl::expected<sgcl::string, sgcl::io::error> combined_output_of(sgcl::io::command& c) {
        auto r = c.combined_output();
        dropped(c);
        return r;
    }
}
