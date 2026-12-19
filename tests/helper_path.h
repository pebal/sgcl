//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

#include <tests/seat_guard.h>

// The path of a helper a test starts or loads (a program, a plugin, a
// directory the build made), which tests/CMakeLists.txt compiles in as the
// helper's place in the build directory ($<TARGET_FILE:…>): the helper of
// that name in the environment's SGCL_TEST_HELPER_DIR when it is set and not
// empty (a program run away from its build directory: the build seat hands
// a test program over with its helpers, tools/build_seat.py, DESIGN 1303),
// else the compiled-in path. Every helper path of the tests goes through it
// and every helper target is listed by sgcl_test_helpers in the build files,
// which is what the seat hands over. The returned text lives as long as the
// program. A program the seat built does not start without the seat's
// variables away from its build directory (tests/seat_guard.h, DESIGN 1343).
inline const char* helper_path(const char* built) {
    const char* dir = std::getenv("SGCL_TEST_HELPER_DIR");
    if (dir == nullptr || *dir == '\0') {
        return built;
    }
    const char* base = built;
    for (const char* c = built; *c != '\0'; ++c) {
        if (*c == '/' || *c == '\\') {
            base = c + 1;
        }
    }
    std::string path = std::string(dir) + "/" + base;
    static std::mutex lock;
    static std::deque<std::string> kept;   // a deque: what it returned stays where it is
    std::lock_guard<std::mutex> hold(lock);
    for (const std::string& k : kept) {
        if (k == path) {
            return k.c_str();
        }
    }
    kept.push_back(std::move(path));
    return kept.back().c_str();
}
