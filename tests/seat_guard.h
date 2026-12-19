//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The build seat's guard (tools/build_seat.py, DESIGN 1343), included by
// tests/source_root.h and tests/helper_path.h. The seat builds every package
// under one build path, renamed to another package's directory between its
// requests: a program it built names that path for its sources, its helpers
// and, through its debug map, its objects, which hold another package's
// files once its request has ended. Such a program is run with the hand-over's
// SGCL_TEST_SOURCE_DIR and SGCL_TEST_HELPER_DIR (the command the answer
// prints), or by the seat itself where it was built.
//
// SGCL_TEST_BUILD_ROOT, the build directory, is compiled in only where the
// build files were configured with SGCL_TEST_SEAT_GUARD=ON, which only the
// seat does (tests/CMakeLists.txt): a program of a plain build of the tree runs
// as it always did. With it, a program that starts without both variables, from
// anywhere but inside that build directory as it stands now, prints a line
// that says why and how to run it, and stops (status 2) before any test runs:
// a copy run away from its directory, or the program run in place under its
// directory's own name while the build path holds another directory.
#if defined(SGCL_TEST_BUILD_ROOT)

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <stdlib.h>
#endif

namespace sgcl_test_seat {

// The path of the running program, empty when the system does not tell it.
// Windows (_get_wpgmptr) and Linux (/proc/self/exe) are UNTESTED: written from
// the platforms' documentation.
inline std::filesystem::path running_program() {
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        return {};
    }
    path.resize(std::strlen(path.c_str()));
    return std::filesystem::path(path);
#elif defined(_WIN32)
    wchar_t* path = nullptr;
    if (_get_wpgmptr(&path) != 0 || path == nullptr) {
        return {};
    }
    return std::filesystem::path(path);
#else
    std::error_code ec;
    std::filesystem::path path = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path() : path;
#endif
}

inline bool set(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && *v != '\0';
}

// Whether the program runs inside the build directory it was built in, as it
// stands now (both paths resolved: a link in either changes nothing).
inline bool inside_build_root() {
    std::error_code ec;
    const std::filesystem::path self = std::filesystem::canonical(running_program(), ec);
    if (ec || self.empty()) {
        return false;
    }
    const std::filesystem::path root = std::filesystem::canonical(std::filesystem::path(SGCL_TEST_BUILD_ROOT), ec);
    if (ec) {
        return false;
    }
    auto r = root.begin();
    auto s = self.begin();
    for (; r != root.end(); ++r, ++s) {
        if (s == self.end() || *s != *r) {
            return false;
        }
    }
    return s != self.end();
}

// Runs before main (an inline variable's initializer): never throws, prints
// and stops when the program would read another package's files.
inline bool check() noexcept {
    if ((set("SGCL_TEST_SOURCE_DIR") && set("SGCL_TEST_HELPER_DIR")) || inside_build_root()) {
        return true;
    }
    std::fprintf(stderr,
                 "this test program was built by the build seat in %s, a build path that holds another package's "
                 "directory between its requests: run without SGCL_TEST_SOURCE_DIR and SGCL_TEST_HELPER_DIR, it "
                 "would read that package's sources, helpers and objects. Run it as the seat's answer says (cd "
                 "<its tree> && SGCL_TEST_SOURCE_DIR=<its tree> SGCL_TEST_HELPER_DIR=<its helpers> <program>: the "
                 "\"command\" of the hand-over, which tools/build_request.py prints), or build it yourself "
                 "(tests/seat_guard.h, DESIGN 1343)\n",
                 SGCL_TEST_BUILD_ROOT);
    std::fflush(stderr);
    std::_Exit(2);
}

inline const bool checked = check();

}  // namespace sgcl_test_seat

#endif
