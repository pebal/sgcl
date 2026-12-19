//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The reference programs of the writers' tests of encoding (package 1599,
// inventory 1273): every program started through tests/common/capped_run.h
// (DESIGN 1596), its runs and its dropped queries counted and printed by the
// test that made them. A run the cap ended is a dropped query: its output is
// never read as the reference's answer, and a test whose one batch is
// dropped fails, saying so (RULES section 7). The helpers of the references
// lie beside the tests (tests/encoding/<format>/, tests/encoding/oracle/);
// a C helper is compiled with the system's cc and a Go helper built with go
// at the first use, once per process, as tests/codec/oracle.h does.
#pragma once

#if defined(_WIN32)
#error "tests/encoding/reference_runs.h runs POSIX programs: include it behind #if !defined(_WIN32)"
#endif

#include <gtest/gtest.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>

namespace enc_ref {
    namespace fs = std::filesystem;

    // A word for the shell, in single quotes
    inline std::string q(const std::string& s) {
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

    inline std::string source(const char* relative) {
        return (source_root() / relative).string();
    }

    inline void put(const fs::path& p, const std::string& data) {
        std::ofstream out(p, std::ios::binary);
        out.write(data.data(), std::streamsize(data.size()));
    }

    inline std::string slurp(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // The runs of one test: printed at its end ("<what>: N runs, M dropped")
    struct runs {
        const char* what;
        int made = 0;
        int dropped = 0;

        explicit runs(const char* w) : what(w) {}
        runs(const runs&) = delete;
        runs& operator=(const runs&) = delete;

        ~runs() {
            std::printf("[ refs     ] %s: %d runs of a reference, %d dropped\n", what, made, dropped);
        }

        // A run under the cap; a dropped one fails the test, its output
        // emptied so that nothing reads it as an answer
        sgcl_test::capped_run operator()(const std::string& command, unsigned seconds = 120, const sgcl_test::capped_options& o = {}) {
            ++made;
            sgcl_test::capped_run r = sgcl_test::run_capped(command, seconds, o);
            if (r.capped) {
                ++dropped;
                ADD_FAILURE() << "a dropped query: " << command.substr(0, 200) << " past its cap of " << seconds << " s";
                r.out.clear();
                r.status = -1;
            }
            return r;
        }
    };

    // Whether a program is on the PATH
    inline bool have(const std::string& program) {
        return sgcl_test::run_capped("/bin/sh -c " + q("command -v " + program), 20).status == 0;
    }

    // The first of the programs on the PATH, or ""
    inline std::string first_of(std::initializer_list<const char*> programs) {
        for (const char* p : programs) {
            if (have(p)) {
                return p;
            }
        }
        return {};
    }

    // A helper built once per process by a command whose "{out}" is the
    // program's path (a C file compiled with cc, a Go program built with
    // go); "" when it cannot be
    inline std::string built(const std::string& name, const std::string& command) {
        static std::mutex lock;
        static std::map<std::string, std::string> made;
        std::lock_guard g(lock);
        if (auto it = made.find(name); it != made.end()) {
            return it->second;
        }
        static const fs::path dir = sgcl_test::scratch_dir("enc_refs");
        const fs::path out = dir / name;
        std::string line = command;
        line.replace(line.find("{out}"), 5, q(out.string()));
        const sgcl_test::capped_run r = sgcl_test::run_capped(line, 300, {.merge_err = true});
        std::string path;
        if (r.status == 0 && fs::exists(out)) {
            path = out.string();
        } else {
            std::fprintf(stderr, "enc_ref: %s not built (%d): %s\n", name.c_str(), r.status, r.out.substr(0, 400).c_str());
        }
        made[name] = path;
        return path;
    }

    inline std::string go_helper(const std::string& name, const char* main_go) {
        if (!have("go")) {
            return {};
        }
        // the standard library alone, offline
        return built(name, "/usr/bin/env GOPROXY=off go build -o {out} " + q(source(main_go)));
    }

    // A C helper of the tests compiled with the system's cc and the flags
    // given after its source
    inline std::string c_helper(const std::string& name, const char* source_c, const std::string& flags) {
        if (!have("cc")) {
            return {};
        }
        return built(name, "cc -O1 -o {out} " + q(source(source_c)) + " " + flags);
    }
}
