// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: "is noexcept" is one predicate, for a
// function E4 and W4 check as for a callee they follow: the exception specification the function has, `noexcept`,
// `throw()`, `noexcept(true)` and a `noexcept(expr)` that is true alike. A template's `noexcept(expr)` that depends
// on its parameters is read in each instantiation whose specification the unit evaluated (true: checked; false:
// not); a template's pattern is never read, and an instantiation whose specification was never evaluated is not read
// either. W4 reads a noexcept constructor too. What the old predicate (the written `noexcept` or `throw()` alone)
// did not choose is a row of the new road ("/road": information until its rows are read, DESIGN 1459). Each line
// with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/async/event.h>
#include <stdexcept>
#include <type_traits>

namespace sgcl::fixture_roads {
    int thrower(int x) {
        if (x) throw std::runtime_error("x");
        return x;
    }
    struct Copies {
        Copies() = default;
        Copies(const Copies&) {}
    };

    // ---- E4 -------------------------------------------------------------------------------------------------------
    void written() noexcept {
        throw 1;  // expect: E4
    }
    void spelled_true() noexcept(true) {
        throw 1;  // expect: E4/road
    }
    void computed_true() noexcept(sizeof(int) == 4) {
        throw 2;  // expect: E4/road
    }
    void computed_false() noexcept(sizeof(int) == 3) {
        throw 2;
    }
    int calls_true(int x) noexcept(true) {
        return thrower(x);  // expect: E4/road
    }
    template<class T>
    void per_type() noexcept(std::is_nothrow_copy_constructible_v<T>) {
        throw 3;  // expect: E4/road
    }
    template<class T>
    void never_used() noexcept(std::is_nothrow_copy_constructible_v<T>) {
        throw 4;
    }
    void use_per_type() {
        per_type<int>();
        per_type<Copies>();
    }
    // a callee noexcept(true) ends the program in its own body, and is listed there: not followed
    void calls_noexcept_true() noexcept {
        spelled_true();
    }

    // ---- W4 -------------------------------------------------------------------------------------------------------
    void wakes_written(const async::event& e) noexcept {
        e.set();  // expect: W4
    }
    void wakes_true(const async::event& e) noexcept(true) {
        e.set();  // expect: W4/road
    }
    struct Waker {
        explicit Waker(const async::event& e) noexcept {
            e.set();  // expect: W4/road
        }
    };
    struct WakerThrows {
        explicit WakerThrows(const async::event& e) {
            e.set();
        }
    };
}
