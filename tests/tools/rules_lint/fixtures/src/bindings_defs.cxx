// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies of U1's join across units (package 1481)
// that src/bindings.cxx calls without them; this unit prints its answer for each ({"u1_reach":...}), the driver
// decides src/bindings.cxx's rows by it. Each line with an "expect:" comment says what the lint must find on it; a
// line without one must give nothing.
#include "../sgcl/fixture/bindings.hxx"

namespace sgcl::fixture {
    void Joined::join_none() {
        plain();
    }

    void Joined::join_bind() {
        plain();
        bind();
    }

    void Joined::join_unseen() {
        plain();
        elsewhere();
    }

    void Joined::join_cycle() {
        join_cycle_back();
    }

    void VirtualBase::run() {
        hook();
    }

    void VirtualBase::run_final() {
        sealed();
    }

    void place_untyped(const void* p) {
        (void)(reinterpret_cast<unsigned long>(p) & 7u);
    }

    void place_untyped_far(const void* p) {
        elsewhere_untyped(p);
    }

    void join_fn(Joined& j) {
        j._keep = tracked_ptr<Part>(&j._part);                    // expect: none: a function, not a constructor
    }
}
