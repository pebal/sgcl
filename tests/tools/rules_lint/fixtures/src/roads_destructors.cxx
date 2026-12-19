// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: what a destructor's body reaches
// beyond its own statements. D2 reads a throw in a handler (a `throw;` and a throw of its own: a handler runs outside
// the try block), in a lambda the destructor calls at once, and in the try block of a destructor's function-try-block
// (the handler that ends without a return rethrows). D3 follows, from a destructor the collector runs, a method of
// the unit the destructor calls on its own object (three calls deep, each body once), a lambda it calls at once, a
// local reference bound to a member, and an element of a member container of the library (a range-for's variable,
// operator[], at(), front(), back()): a tracked_ptr element dereferenced is read other than through if_alive(). E4
// reads a written destructor (noexcept by the language) as it reads a noexcept function for the calls it makes: a
// call of a function of the library that throws; a throw in the destructor's own body stays D2's. What these roads
// alone find is a row of the new road ("/road": information until its rows are read, DESIGN 1459). Each line with
// an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <stdexcept>

namespace sgcl::fixture_roads {
    void work() {}
    void fail() { throw std::runtime_error("fail"); }

    // ---- D2 -------------------------------------------------------------------------------------------------------
    struct Thrower {
        ~Thrower() noexcept(false) {  // expect: D1
            throw 1;  // expect: D2
        }
    };
    struct Rethrow {
        ~Rethrow() {
            try {
                work();
            } catch (...) {
                throw;  // expect: D2/road
            }
        }
    };
    struct HandlerThrow {
        ~HandlerThrow() {
            try {
                work();
            } catch (...) {
                throw 2;  // expect: D2/road
            }
        }
    };
    struct FunctionTry {
        ~FunctionTry() try {
            throw 1;  // expect: D2/road
        } catch (...) {
        }
    };
    struct FunctionTryReturns {
        ~FunctionTryReturns() try {
            throw 1;
        } catch (...) {
            return;
        }
    };
    struct CalledAtOnce {
        ~CalledAtOnce() {
            [] { throw 1; }();  // expect: D2/road, E4/road: E4 reads the lambda as a callee of the destructor
        }
    };
    struct Caught {
        ~Caught() {
            try {
                throw 1;
            } catch (...) {
            }
        }
    };

    // ---- E4: a written destructor's calls ---------------------------------------------------------------------------
    struct CallsFail {
        ~CallsFail() {
            fail();  // expect: E4/road
        }
    };
    struct CallsFailNoexcept {
        ~CallsFailNoexcept() noexcept {
            fail();  // expect: E4/road
        }
    };
    struct CallsFailCaught {
        ~CallsFailCaught() {
            try {
                fail();
            } catch (...) {
            }
        }
    };

    // ---- D3 -------------------------------------------------------------------------------------------------------
    struct Node {
        tracked_ptr<Node> next;
        vector<tracked_ptr<Node>> kids;
        int n = 0;
        void unlink() {
            if (next) next->n = 0;
        }
        void unlink_deeper() { unlink(); }
        void quiet() { n = 0; }
        ~Node() {
            next->n = 0;     // expect: D3
            unlink();        // expect: D3/road
            unlink_deeper(); // expect: D3/road
            quiet();
            [this] {
                if (next) next->n = 1;  // expect: D3/road
            }();
            auto& nx = next;
            if (nx) nx->n = 2;  // expect: D3/road
            for (auto& k : kids)
                if (k) k->n = 3;  // expect: D3/road
            if (!kids.empty()) kids[0]->n = 4;  // expect: D3/road
            if (!kids.empty()) kids.front()->n = 5;  // expect: D3/road
            if (auto alive = next.if_alive()) alive->n = 6;
        }
    };
    void make_nodes() {
        tracked_ptr<Node> a = make_tracked<Node>();
        (void)a;
    }
}
