// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a function declared noexcept does not throw (RULES 4
// "noexcept", 5 "Exceptions"), code E4 — in a function whose specification is noexcept, outside a try, a throw, or
// a call of a function of the library that throws: its body, outside a try, holds a throw or such a call, followed
// through the unit's calls; a `throw;` lets out what its try block throws. The calls do not follow a broken
// precondition (a logic_error and its kin, bad_expected_access, ...: the caller's to keep), a consteval function, a
// call of std (std declares narrow contracts without noexcept) or a function whose body the unit does not see; a
// lambda's body, an unevaluated operand and a function that may throw are not read. Since package 1459 a
// noexcept(expr) is read in each instantiation whose specification is true, and a written destructor for the calls it
// makes (its own throw is D2's): rows of a new road, "/road" (src/roads_noexcept.cxx, src/roads_destructors.cxx).
// Each line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <exception>
#include <stdexcept>
#include <vector>

namespace sgcl::fixture_e4 {
    int unseen(int x);   // no body in the unit: not followed
    int quiet(int x) noexcept;

    int may_throw(int x) {
        if (x < 0) throw std::runtime_error("negative");  // expect: none: not noexcept
        return x;
    }
    int narrow(int x) {
        if (x < 0) throw std::out_of_range("a broken precondition");  // expect: none: not noexcept
        return x;
    }
    consteval int checked(int x) {
        if (x < 0) throw "a pattern that does not fit";  // expect: none: a compile error, never run
        return x;
    }
    int through(int x) { return may_throw(x) + 1; }  // throws through may_throw
    int guarded(int x) {
        try {
            return may_throw(x);
        } catch (...) {
            return 0;
        }
    }
    int ends(int x) noexcept {
        return may_throw(x);  // expect: E4: ends the program here, so its callers are not listed
    }

    struct thrower {
        explicit thrower(int x) {
            if (x == 0) throw std::runtime_error("zero");  // expect: none: not noexcept
        }
    };
    struct calm {
        calm() noexcept {}
    };

    int throws() noexcept {
        throw std::logic_error("never");  // expect: E4: a throw
    }

    int calls() noexcept {
        return may_throw(1) + through(2) + guarded(3) + ends(4) + unseen(5);  // expect: E4, E7: may_throw and through; E7: no unit holds the body it reaches, undecided
    }

    void constructs() noexcept {
        thrower t(1);  // expect: E4: a constructor that throws
        calm c;        // expect: none
        (void)t;
        (void)c;
    }

    int caught() noexcept {
        try {
            throw std::logic_error("caught");  // expect: none: in a try
        } catch (...) {
            return may_throw(2);  // expect: E4: a handler runs outside the try
        }
    }

    int rethrows() noexcept {
        try {
            return may_throw(3);  // expect: none: in a try
        } catch (...) {
            throw;  // expect: E4: a rethrow of what may_throw threw
        }
    }

    int rethrows_nothing() noexcept {
        try {
            return quiet(3) + narrow(4);
        } catch (...) {
            throw;  // expect: none: the try block throws nothing the calls follow
        }
    }

    int preconditions() noexcept {
        return narrow(1) + checked(2);  // expect: none: a broken precondition and a consteval call
    }

    int direct_precondition() noexcept {
        throw std::out_of_range("still a throw");  // expect: E4: a throw of its own, of any type
    }

    int calm_calls() noexcept {
        std::vector<int> v;
        v.push_back(1);              // expect: none: std's
        return quiet(v[0]);          // expect: none: noexcept
    }

    void unevaluated() noexcept {
        (void)sizeof(may_throw(1));  // expect: none: unevaluated
        (void)noexcept(may_throw(1));
        auto later = [] { return may_throw(1); };  // expect: none: a lambda's body
        (void)later;
        if constexpr (false) {
            may_throw(4);  // expect: none: a discarded branch
        }
    }

    constexpr int folded(int x) noexcept {
        if consteval {
            if (x < 0) throw "a constant that does not fold";  // expect: none: only in constant evaluation
        }
        return x;
    }

    template<class T>
    int conditional(T x) noexcept(sizeof(T) > 1) {
        return may_throw(int(x));  // expect: E4/road: true for int (conditional(1)), false for char
    }
    template<class T>
    int plain(T x) noexcept {
        return may_throw(int(x));  // expect: E4: noexcept as written, in the instantiation
    }
    int both() {
        return conditional(1) + conditional('a') + plain(1) + folded(2);
    }

    struct closing {
        ~closing() {
            may_throw(5);  // expect: E4/road: a written destructor's call (package 1459)
        }
    };

    // std::rethrow_exception is a throw (DESIGN 1130): a walk keeps the first error and rethrows it after the walk
    void kept_rethrown(std::exception_ptr e) {
        if (e) std::rethrow_exception(e);  // expect: none: not noexcept
    }
    void rethrown_here(std::exception_ptr e) noexcept {
        std::rethrow_exception(e);  // expect: E4: a rethrow of what the pointer holds
    }
    void rethrown_through(std::exception_ptr e) noexcept {
        kept_rethrown(e);  // expect: E4: kept_rethrown rethrows
    }
    struct QuietWakes {
        QuietWakes() noexcept;
        ~QuietWakes();
    };
    void rethrown_quietly(std::exception_ptr e) noexcept {
        QuietWakes quiet;
        kept_rethrown(e);  // expect: none: a wake's rethrow, which a QuietWakes scope rules out
    }
    void rethrown_caught(std::exception_ptr e) noexcept {
        try {
            kept_rethrown(e);  // expect: none: in a try
        } catch (...) {
        }
    }
}

// package 1341 (review D3): a function that may throw two things is named by the least of them by name
// (std::overflow_error before std::runtime_error), not by the first its walk met
namespace sgcl::fixture_e4_order {
    void throws_runtime(int x) {
        if (x < 0) throw std::runtime_error("runtime");  // expect: none: not noexcept
    }
    void throws_overflow(int x) {
        if (x > 9) throw std::overflow_error("overflow");  // expect: none: not noexcept
    }
    void throws_both(int x) {
        throws_runtime(x);
        throws_overflow(x);
    }
    void calls_both(int x) noexcept {
        throws_both(x);  // expect: E4: throws_both throws two things
    }
}
