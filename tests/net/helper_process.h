//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The helper programs of the network tests (Go peers, Python servers), built
// and run so that test programs running at once share no file and a helper
// ends on every outcome of its test (fix-load-net, 2026-10-16).
//
// go_helper(source, name): `go build` of a main.go (a path under the source
// root) into one directory of this program's own temporary directory
// (tests/common/temp_dir.h: sgcl_test::scratch_dir, removed when the program
// ends). A fixed path in the shared temp directory was rebuilt by every test
// program that ran (several copies at once, other worktrees), so a program
// could run another's build of another source, and the binaries stayed
// behind.
//
// helper_process: the command under popen as `echo $$; exec <the command
// under its cap>` (tests/net/capped_starts.h, DESIGN 1603), so the first
// line is the pid of the cap's wrapper and this program its parent. The
// destructor stops it (SIGTERM to the wrapper, which kills the helper's
// group) and reaps it on every way out of the test: the end, a failed
// ASSERT that returns early, an exception. The wrapper also ends the group
// within a second when this program is killed first (an alarm, a crash),
// which no destructor sees, and at the cap, a net for a helper that hangs:
// past_cap() and note() tell a failed read whether the cap can have ended
// it. Before, a failed assertion left the server running, and a /quit that
// did not get through left pclose waiting for it forever.
#pragma once

#include <tests/common/temp_dir.h>
#include <tests/net/capped_starts.h>
#include <tests/source_root.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <sys/types.h>
#include <unistd.h>

namespace test_helpers {
    // The directory of the helper binaries: one of the program's own, made at the first use
    inline const std::filesystem::path& helpers_dir() {
        static const std::filesystem::path dir = sgcl_test::scratch_dir("helpers");
        return dir;
    }

    // `go build` of source (relative to the source root) into helpers_dir()/name,
    // under the build's cap: the binary's path, "" when there is no go or the
    // build fails (a build the cap ended fails the test). Each caller keeps
    // the result in a static, so a binary is built once per process
    inline std::string go_helper(const std::string& source, const std::string& name) {
        if (!have_tool("go")) {
            return std::string();
        }
        const auto out = helpers_dir() / name;
        if (status_of("go build -o '" + out.string() + "' '" + (source_root() / source).string() + "' 2>&1", BuildCap) != 0) {
            return std::string();
        }
        return out.string();
    }

    class helper_process {
    public:
        // command: one simple command, its words and its redirections (a
        // pipeline goes in `sh -c "..."`), run under the cap of `seconds`
        helper_process(const std::string& command, unsigned seconds)
        : _program(program_of(command))
        , _seconds(seconds) {
            _p = ::popen(("echo $$; exec " + sgcl_test::capped_command(command, seconds)).c_str(), "r");
            std::string first;
            if (_p && read_line(first)) {
                _pid = pid_t(std::atol(first.c_str()));
            }
        }

        ~helper_process() {
            stop();
        }

        helper_process(const helper_process&) = delete;
        helper_process& operator=(const helper_process&) = delete;

        explicit operator bool() const noexcept {
            return _p && _pid > 0;
        }

        // The pid of the cap's wrapper: a signal to it ends the helper's group
        pid_t pid() const noexcept {
            return _pid;
        }

        // Whether the cap can have ended the helper: only once it has run that long
        bool past_cap() const {
            return std::chrono::steady_clock::now() - _start >= std::chrono::seconds(_seconds);
        }

        // For a failed read: what the cap has to do with it
        std::string note() const {
            return past_cap() ? dropped_query(_program, _seconds) : _program + " ended or wrote nothing within its cap of " + std::to_string(_seconds) + " s";
        }

        // The next line the helper wrote, without its end; false at the end of its output
        bool read_line(std::string& line) {
            line.clear();
            char buf[512];
            while (_p && std::fgets(buf, sizeof buf, _p)) {
                line += buf;
                if (!line.empty() && line.back() == '\n') {
                    line.pop_back();
                    return true;
                }
            }
            return !line.empty();
        }

        // The port of a first line "port N" (a Go peer's, the Python server's); 0 when there is none
        int read_port() {
            std::string line;
            if (!read_line(line) || line.compare(0, 5, "port ") != 0) {
                return 0;
            }
            return std::atoi(line.c_str() + 5);
        }

        // SIGTERM to the wrapper, which kills the helper's group, then its end
        // waited for (pclose); what it wrote after is dropped. A wrapper that
        // ended already (/quit) is a zombie until pclose reaps it, so its pid
        // is still its own when the signal goes
        void stop() {
            if (_pid > 0) {
                ::kill(_pid, SIGTERM);
                _pid = 0;
            }
            if (_p) {
                ::pclose(_p);
                _p = nullptr;
            }
        }

    private:
        FILE* _p = nullptr;
        pid_t _pid = 0;
        std::string _program;
        unsigned _seconds = 0;
        std::chrono::steady_clock::time_point _start = std::chrono::steady_clock::now();
    };
}
