// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies src/slots_apart.cxx calls (fix round 2
// of package 1481, R1-D1). This unit prints each parameter's slot, empty where nothing writes into it.
#include <exception>
#include <stdexcept>

namespace sgcl::fixture_apart {
    int looks = 0;

    void looked_at(std::exception_ptr& e) {
        if (e) ++looks;
    }

    void filled(std::exception_ptr& e) {
        try {
            throw std::runtime_error("filled");
        } catch (...) {
            e = std::current_exception();
        }
    }

    struct Peeker {
        explicit Peeker(std::exception_ptr& e);
        bool seen;
    };

    Peeker::Peeker(std::exception_ptr& e)
    : seen(bool(e)) {
    }
}
