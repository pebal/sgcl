// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7's slot of a parameter whose function another
// unit defines (fix round 2 of package 1481, R1-D1; the reviewer's pair). The unit holding the body
// (src/slots_apart_defs.cxx) prints the parameter's slot whether or not it writes into it: one it walked and found
// unwritten adds nothing to the caller's typed capture, so a handler of std::system_error takes the rethrow (none);
// one it writes gives what it writes (a row); a constructor that only reads its parameter is a function as any other
// (none). A parameter whose body no unit of the run holds stays any exception (src/slots_forms.cxx: collected). Each
// line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <exception>
#include <stdexcept>
#include <system_error>

namespace sgcl::fixture_apart {
    int refused(int x) {
        if (x < 0) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        return x;
    }
    void looked_at(std::exception_ptr& e);    // src/slots_apart_defs.cxx: reads e, writes nothing into it
    void filled(std::exception_ptr& e);       // src/slots_apart_defs.cxx: writes a std::runtime_error into e
    struct Peeker {
        explicit Peeker(std::exception_ptr& e);  // src/slots_apart_defs.cxx: reads e alone
        bool seen;
    };

    int looked() noexcept {
        std::exception_ptr e;
        try {
            (void)refused(-1);
        } catch (...) {
            e = std::current_exception();
        }
        looked_at(e);
        try {
            if (e) std::rethrow_exception(e);
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    int written() noexcept {
        std::exception_ptr e;
        filled(e);
        try {
            if (e) std::rethrow_exception(e);  // expect: E7: the other unit writes std::runtime_error into the parameter
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    int peeked() noexcept {
        std::exception_ptr e;
        try {
            (void)refused(-1);
        } catch (...) {
            e = std::current_exception();
        }
        Peeker p(e);
        try {
            if (e) std::rethrow_exception(e);
        } catch (const std::system_error&) {
            return p.seen ? 0 : 2;
        }
        return 1;
    }
}
