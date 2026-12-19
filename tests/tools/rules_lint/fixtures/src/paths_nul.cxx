// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): P5 (information, package 1506; RULES 5 "Checks"): a
// text parameter of a public function (sgcl/fixture/system_ints.hxx) whose text reaches a call of the system taking
// a path, in the body or through a function of the unit, with no nul_inside on the way; none where the entry or the
// helper on the way tests it, none where no system call takes it. Each line with an "expect:" comment says what the
// lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/system_ints.hxx"

#include <string>
#include <string_view>

extern "C" int open(const char* path, int flags, ...);
extern "C" int unlink(const char* path);

namespace sgcl::fixture_paths {
    bool nul_inside(std::string_view s) noexcept {
        return s.find('\0') != std::string_view::npos;
    }
    int open_raw(std::string_view path) {  // expect: P5: open, no test
        return open(path.data(), 0);
    }
    int open_tested(std::string_view path) {
        if (nul_inside(path)) return -1;
        return open(path.data(), 0);
    }
    static int unlink_text(std::string_view p) {
        std::string c(p);
        return unlink(c.c_str());
    }
    int remove_via(std::string_view path) {  // expect: P5: through a function of the unit
        return unlink_text(path);
    }
    static int unlink_checked(std::string_view p) {
        if (nul_inside(p)) return -1;
        std::string c(p);
        return unlink(c.c_str());
    }
    int remove_tested_in_helper(std::string_view path) {
        return unlink_checked(path);
    }
    int count_bytes(std::string_view text) {
        return int(text.size());
    }
    // a path joined from the text (fix round 1): by +, by += and by append, each both ways
    int open_joined(std::string_view dir) {  // expect: P5: the path joined with a name carries the text to open
        std::string full = std::string(dir) + "/data";
        return open(full.c_str(), 0);
    }
    int open_appended(std::string_view dir) {  // expect: P5: += carries the text into the local
        std::string full = "/base/";
        full += dir;
        return open(full.c_str(), 0);
    }
    int open_appended_call(std::string_view dir) {  // expect: P5: append carries it the same way
        std::string full;
        full.append(dir);
        return open(full.c_str(), 0);
    }
    int open_joined_tested(std::string_view dir) {
        if (nul_inside(dir)) return -1;
        std::string full = std::string(dir) + "/data";
        return open(full.c_str(), 0);
    }
}
