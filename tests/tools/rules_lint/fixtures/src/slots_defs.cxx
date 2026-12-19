// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the bodies src/slots.cxx calls without holding
// them (package 1481): a parameter a capture fills, a waiter's field another unit reads, a coroutine whose task
// another unit waits for. Nothing here is noexcept: no line gives a row.
#include "slots_shared.hxx"
#include <stdexcept>
#include <system_error>

namespace sgcl::fixture_slots {
    int wake_there(int x) {
        if (x < 0) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        return x;
    }
    int other_there(int x) {
        if (x > 100) throw std::runtime_error("other");
        return x;
    }
    void fill(std::exception_ptr& out) {
        try {
            (void)wake_there(1);
        } catch (...) {
            out = std::current_exception();
        }
    }
    void fill_other(std::exception_ptr& out) {
        try {
            (void)(wake_there(1) + other_there(2));
        } catch (...) {
            out = std::current_exception();
        }
    }
    void serve(Waiter& w) {
        try {
            (void)wake_there(1);
        } catch (...) {
            w.error = std::current_exception();
        }
    }
    void serve_other(OtherWaiter& w) {
        try {
            (void)(wake_there(1) + other_there(2));
        } catch (...) {
            w.error = std::current_exception();
        }
    }
    async::task<int> lookup(int x) {
        co_return wake_there(x);
    }
    async::task<int> lookup_other(int x) {
        co_return wake_there(x) + other_there(x);
    }
    void cancel_chan(Chan<int>& c) {
        std::exception_ptr failed;
        try {
            c.close();
        } catch (...) {
            if (!failed) failed = std::current_exception();
        }
        if (failed) std::rethrow_exception(failed);
    }
}
