// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7's rethrown types (package 1481), what
// src/slots.cxx and src/slots_defs.cxx share. A small task of the fixture's own (sgcl::async::task, the name the
// walk reads), whose wait and co_await rethrow what its coroutine let out, as the library's task does; the
// functions of src/slots_defs.cxx, whose bodies the other unit does not hold.
#pragma once

#include <coroutine>
#include <exception>
#include <utility>

namespace sgcl::async {
    template<class T>
    class task {
    public:
        struct promise_type {
            T value{};
            std::exception_ptr error;
            task get_return_object() noexcept { return task(std::coroutine_handle<promise_type>::from_promise(*this)); }
            std::suspend_never initial_suspend() noexcept { return {}; }
            std::suspend_always final_suspend() noexcept { return {}; }
            void return_value(T v) noexcept { value = v; }
            void unhandled_exception() noexcept { error = std::current_exception(); }
        };
        struct awaiter {
            std::coroutine_handle<promise_type> h;
            bool await_ready() const noexcept { return true; }
            void await_suspend(std::coroutine_handle<>) const noexcept {}
            T await_resume() {
                if (h.promise().error) std::rethrow_exception(h.promise().error);
                return h.promise().value;
            }
        };
        explicit task(std::coroutine_handle<promise_type> h) noexcept : _h(h) {}
        task(task&& o) noexcept : _h(std::exchange(o._h, {})) {}
        task(const task&) = delete;
        T result() {
            if (_h.promise().error) std::rethrow_exception(_h.promise().error);
            return _h.promise().value;
        }
        T wait() { return result(); }
        awaiter operator co_await() noexcept { return awaiter{_h}; }

    private:
        std::coroutine_handle<promise_type> _h;
    };

    template<class T>
    task<T> spawn(task<T> t) {
        return task<T>(std::move(t));
    }
}

namespace sgcl::fixture_slots {
    // src/slots_defs.cxx
    void fill(std::exception_ptr& out);        // captures a wake's std::system_error into its parameter
    void fill_other(std::exception_ptr& out);  // and a std::runtime_error too
    struct Waiter {
        std::exception_ptr error;  // the server's side writes it (serve, in the other unit)
    };
    void serve(Waiter& w);  // a wake's std::system_error into the waiter's field
    struct OtherWaiter {
        std::exception_ptr error;
    };
    void serve_other(OtherWaiter& w);  // a std::runtime_error into the waiter's field
    struct LonelyWaiter {
        std::exception_ptr error;  // no unit of the run writes it
    };
    async::task<int> lookup(int x);        // a coroutine whose body lets out std::system_error
    async::task<int> lookup_other(int x);  // and std::runtime_error

    // the channel's close of the library (sgcl/async/channel.h, ChannelState::close): every waiter woken, the first
    // error kept through two parameters, close's own local, then _close_list's, then the noexcept _close_wake's,
    // and rethrown after the walk; a waiter's wake starts the workers, whose start (src/slots_start.cxx, a unit of
    // its own, as the scheduler's start lies in src/async/scheduler.cpp) rethrows the refusal
    void start_workers();
    struct ChanWaiter {
        int n = 0;
        void wake() { start_workers(); }
    };
    template<class T>
    struct Chan {
        ChanWaiter waiters[2];
        void close() {
            std::exception_ptr failed;
            _close_list(failed);
            if (failed) std::rethrow_exception(failed);
        }
        void _close_list(std::exception_ptr& failed) {
            for (auto& w : waiters) _close_wake(w, failed);
        }
        static void _close_wake(ChanWaiter& w, std::exception_ptr& failed) noexcept {
            try {
                w.wake();
            } catch (...) {
                if (!failed) failed = std::current_exception();
            }
        }
    };
    void cancel_chan(Chan<int>& c);  // the reactor's cancel: the close's error kept in a local and rethrown

    // fix round 1 (D2): when_all's AwaitInto (sgcl/async/when.h) with its constructor in another unit
    // (src/slots_start.cxx): the caller's local bound by a reference member, written through it
    struct Collect {
        std::exception_ptr& _error;
        explicit Collect(std::exception_ptr& e) noexcept;
        void take();
    };
}
