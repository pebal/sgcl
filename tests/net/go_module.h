//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A helper program of the tests in Go that imports a package of the Go
// module cache (golang.org/x/net, github.com/gosnmp/gosnmp): an independent
// implementation run, never read (RULES section 1). Built once per process
// in a module of its own in the program's temporary directory: its main.go
// copied there, a go.mod requiring the modules named, the build offline
// (GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off), so a module absent from the
// cache fails the build and the test skips with that reason, never fetches.
// The build itself runs under the time cap of tests/common/capped_run.h.
// A helper that serves (a server read line by line through helper_process)
// runs under the cap too; cap_clock tells whether the cap can have ended
// it: only once its run has lasted the cap.
#pragma once

#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace go_module {
    // The binary of `source` (a main.go, its path from the source root)
    // built in a module `name` requiring `modules` ("golang.org/x/net
    // v0.61.0", one module a line); "" when there is no go or the build
    // fails (the reason in why)
    inline std::string build(const std::string& source, const std::string& name, const std::string& modules, std::string* why = nullptr) {
        auto r = sgcl_test::run_capped("go version", 30);
        if (r.status != 0) {
            if (why) {
                *why = "no go on this machine";
            }
            return {};
        }
        const std::filesystem::path dir = sgcl_test::scratch_dir("go_" + name);
        std::error_code ec;
        std::filesystem::copy_file(source_root() / source, dir / "main.go", std::filesystem::copy_options::overwrite_existing, ec);
        std::ofstream(dir / "go.mod") << "module " << name << "\n\ngo 1.23\n" << (modules.empty() ? std::string() : "\nrequire (\n" + modules + ")\n");
        const std::filesystem::path out = dir / name;
        auto b = sgcl_test::run_capped("/usr/bin/env GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off go build -o '" + out.string() + "' .", 300, {.dir = dir, .merge_err = true});
        if (b.status != 0 || !std::filesystem::exists(out)) {
            if (why) {
                *why = b.capped ? "the build passed its cap of 300 s" : "the build failed (a module absent from the cache?): " + b.out;
            }
            return {};
        }
        return out.string();
    }

    // The clock of a helper started under a cap of `seconds` and read while
    // it runs: a query the cap dropped is one whose helper had run the cap
    struct cap_clock {
        std::string program;
        int seconds;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

        bool past() const {
            return std::chrono::steady_clock::now() - start >= std::chrono::seconds(seconds);
        }

        // 1 when the cap can have ended the helper, else 0
        int dropped() const {
            return past() ? 1 : 0;
        }

        // For a failed read: what the cap has to do with it
        std::string note() const {
            return past() ? "a dropped query: " + program + " past its cap of " + std::to_string(seconds) + " s"
                          : program + " ended or wrote nothing within its cap of " + std::to_string(seconds) + " s";
        }
    };
}
