// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7's slot forms each both ways (fix round 1 of
// package 1481, D2 and D5). Each row is a rethrow under a handler of std::system_error of a slot that holds a second
// type (std::runtime_error) or any exception; each none the same holding std::system_error alone. D2: a reference
// member bound to the caller's local (when_all's AwaitInto), here and with its constructor in another unit, and a
// field written through an accessor's reference; D5: make_exception_ptr, std::exchange, std::swap, an optional's
// emplace, * and value(), a brace list, a constructor's member init, a static, a
// jthread, a list's emplace and a deque's emplace_front, a function returning a task, a task's result(), a co_await
// of an awaiter that is no task. Each line with an "expect:" comment says what the lint must find on it; a line
// without one must give nothing.
#include "slots_shared.hxx"
#include <deque>
#include <list>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace sgcl::fixture_forms {
    int sys_here(int x) {
        if (x < 0) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        return x;
    }
    int other_here(int x) {
        if (x > 100) throw std::runtime_error("other");
        return x;
    }

    // D2: a reference member bound to the caller's local: the local's address leaves (any exception); a member by
    // value takes a copy, and the local stays null
    struct Into {
        std::exception_ptr& _error;
        explicit Into(std::exception_ptr& e) noexcept : _error(e) {}
        void take() noexcept {
            try {
                (void)sys_here(-1);
            } catch (...) {
                if (!_error) _error = std::current_exception();
            }
        }
    };
    void gather() {
        std::exception_ptr error;
        Into(error).take();
        if (error) std::rethrow_exception(error);
    }
    int gathered() noexcept {
        try {
            gather();  // expect: E7: the local bound by Into's reference member holds any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    struct IntoCopy {
        std::exception_ptr _error;
        explicit IntoCopy(std::exception_ptr e) noexcept : _error(std::move(e)) {}
        void take() noexcept {
            try {
                (void)other_here(200);
            } catch (...) {
                _error = std::current_exception();
            }
        }
    };
    void gather_copy() {
        std::exception_ptr error;
        IntoCopy(error).take();
        if (error) std::rethrow_exception(error);
    }
    int gathered_copy() noexcept {
        try {
            gather_copy();
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    // the same with Collect's constructor in src/slots_start.cxx: decided by what that unit prints
    void collect() {
        std::exception_ptr error;
        fixture_slots::Collect(error).take();
        if (error) std::rethrow_exception(error);
    }
    int collected() noexcept {
        try {
            collect();  // expect: E7: another unit's constructor binds the local, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // D2: a field written through the reference an accessor returns (any exception), and one an accessor reads by
    // a const reference (typed)
    class Keeper {
    public:
        void run() {
            try {
                (void)sys_here(-1);
            } catch (...) {
                slot() = std::current_exception();
            }
        }
        void finish() {
            if (_e) std::rethrow_exception(_e);
        }
        void clear() noexcept { _e = nullptr; }

    private:
        std::exception_ptr& slot() { return _e; }
        std::exception_ptr _e;
    };
    int kept_through_accessor() noexcept {
        Keeper k;
        k.clear();
        k.run();
        try {
            k.finish();  // expect: E7: a field written through an accessor's reference, any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    class Reader {
    public:
        void run() {
            try {
                (void)sys_here(-1);
            } catch (...) {
                _e = std::current_exception();
            }
        }
        bool failed() const { return bool(peek()); }
        void finish() {
            if (_e) std::rethrow_exception(_e);
        }

    private:
        const std::exception_ptr& peek() const { return _e; }
        std::exception_ptr _e;
    };
    int read_through_accessor() noexcept {
        Reader r;
        r.run();
        try {
            if (r.failed()) r.finish();
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // D5: make_exception_ptr
    int made_other() noexcept {
        std::exception_ptr e = std::make_exception_ptr(std::runtime_error("made"));
        try {
            std::rethrow_exception(e);  // expect: E7: std::runtime_error made into the pointer
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int made_system() noexcept {
        std::exception_ptr e =
            std::make_exception_ptr(std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again)));
        try {
            std::rethrow_exception(e);
        } catch (const std::system_error&) {
            return 0;
        }
    }

    // D5: std::exchange and std::swap carry the slot they read
    int exchanged(bool other) noexcept {
        std::exception_ptr a, b;
        try {
            (void)other_here(other ? 200 : 1);
        } catch (...) {
            a = std::current_exception();
        }
        b = std::exchange(a, nullptr);
        try {
            if (b) std::rethrow_exception(b);  // expect: E7: std::runtime_error through std::exchange
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int exchanged_system() noexcept {
        std::exception_ptr a, b;
        try {
            (void)sys_here(-1);
        } catch (...) {
            a = std::current_exception();
        }
        b = std::exchange(a, nullptr);
        try {
            if (b) std::rethrow_exception(b);
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int swapped() noexcept {
        std::exception_ptr a, b;
        try {
            (void)other_here(200);
        } catch (...) {
            a = std::current_exception();
        }
        std::swap(a, b);
        try {
            if (b) std::rethrow_exception(b);  // expect: E7: std::runtime_error through std::swap
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int swapped_system() noexcept {
        std::exception_ptr a, b;
        try {
            (void)sys_here(-1);
        } catch (...) {
            a = std::current_exception();
        }
        std::swap(a, b);
        try {
            if (b) std::rethrow_exception(b);
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // D5: an optional's emplace, * and value()
    int kept_optional() noexcept {
        std::optional<std::exception_ptr> kept;
        try {
            (void)other_here(200);
        } catch (...) {
            kept.emplace(std::current_exception());
        }
        try {
            if (kept) std::rethrow_exception(*kept);  // expect: E7: std::runtime_error kept in an optional
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int kept_optional_system() noexcept {
        std::optional<std::exception_ptr> kept;
        try {
            (void)sys_here(-1);
        } catch (...) {
            kept.emplace(std::current_exception());
        }
        try {
            if (kept) std::rethrow_exception(kept.value());
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int valued_optional() noexcept {
        std::optional<std::exception_ptr> kept;
        try {
            (void)other_here(200);
        } catch (...) {
            kept = std::current_exception();
        }
        try {
            if (kept) std::rethrow_exception(kept.value());  // expect: E7: std::runtime_error through value()
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // D5: a slot field given in a brace list, and by a constructor's member init
    struct BracedOther {
        std::exception_ptr e;
    };
    struct BracedSystem {
        std::exception_ptr e;
    };
    int braced_other() noexcept {
        BracedOther b{std::make_exception_ptr(std::runtime_error("braced"))};
        try {
            std::rethrow_exception(b.e);  // expect: E7: std::runtime_error given in a brace list
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int braced_system() noexcept {
        BracedSystem b{std::make_exception_ptr(std::system_error(std::make_error_code(std::errc::interrupted)))};
        try {
            std::rethrow_exception(b.e);
        } catch (const std::system_error&) {
            return 0;
        }
    }
    struct InitOther {
        std::exception_ptr e;
        InitOther() : e(std::make_exception_ptr(std::runtime_error("init"))) {}
    };
    struct InitSystem {
        std::exception_ptr e;
        InitSystem() : e(std::make_exception_ptr(std::system_error(std::make_error_code(std::errc::interrupted)))) {}
    };
    int init_other() noexcept {
        InitOther h;
        try {
            std::rethrow_exception(h.e);  // expect: E7: std::runtime_error given by the member init
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int init_system() noexcept {
        InitSystem h;
        try {
            std::rethrow_exception(h.e);
        } catch (const std::system_error&) {
            return 0;
        }
    }

    // D5: a static slot, written by one function and rethrown by another
    struct Statics {
        static std::exception_ptr other;
        static std::exception_ptr system;
    };
    std::exception_ptr Statics::other;
    std::exception_ptr Statics::system;
    void keep_statics() {
        try {
            (void)other_here(200);
        } catch (...) {
            Statics::other = std::current_exception();
        }
        try {
            (void)sys_here(-1);
        } catch (...) {
            Statics::system = std::current_exception();
        }
    }
    int static_other() noexcept {
        try {
            if (Statics::other) std::rethrow_exception(Statics::other);  // expect: E7: std::runtime_error in a static
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int static_system() noexcept {
        try {
            if (Statics::system) std::rethrow_exception(Statics::system);
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // D5: the table at a jthread, a list's emplace and a deque's emplace_front; a default jthread starts nothing
    int jthread_started() noexcept {
        std::jthread t([] {});  // expect: E7: a jthread's start throws std::system_error under noexcept
        return 1;
    }
    int jthread_default() noexcept {
        std::jthread t;
        return t.joinable() ? 1 : 0;
    }
    int listed(std::list<std::thread>& ts) noexcept {
        ts.emplace(ts.end(), [] {});  // expect: E7: a list's emplace starts a thread under noexcept
        return 1;
    }
    int listed_count(std::list<int>& xs) noexcept {
        xs.emplace(xs.end(), 1);
        return 1;
    }
    int fronted(std::deque<std::thread>& ts) noexcept {
        ts.emplace_front([] {});  // expect: E7: a deque's emplace_front starts a thread under noexcept
        return 1;
    }

    // D5: a function that returns a task (no coroutine), a task's result(), a co_await of an awaiter that is no task
    async::task<int> body_other(int x) {
        co_return other_here(x);
    }
    async::task<int> body_system(int x) {
        co_return sys_here(x);
    }
    async::task<int> make_other() {
        return body_other(200);
    }
    async::task<int> make_system() {
        return body_system(-1);
    }
    int returned_other() noexcept {
        try {
            return make_other().wait();  // expect: E7: the returned call's coroutine lets out std::runtime_error
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int returned_system() noexcept {
        try {
            return make_system().wait();
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int resulted_other() noexcept {
        try {
            return body_other(200).result();  // expect: E7: result() rethrows the coroutine's std::runtime_error
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int resulted_system() noexcept {
        try {
            return body_system(-1).result();
        } catch (const std::system_error&) {
            return 0;
        }
    }
    struct ReadyOther {
        bool await_ready() const noexcept { return true; }
        void await_suspend(std::coroutine_handle<>) const noexcept {}
        int await_resume() { return other_here(200); }
    };
    struct ReadySystem {
        bool await_ready() const noexcept { return true; }
        void await_suspend(std::coroutine_handle<>) const noexcept {}
        int await_resume() { return sys_here(-1); }
    };
    async::task<int> awaits_other() {
        co_return co_await ReadyOther{};
    }
    async::task<int> awaits_system() {
        co_return co_await ReadySystem{};
    }
    int ready_other() noexcept {
        try {
            return awaits_other().wait();  // expect: E7: the awaiter's await_resume lets out std::runtime_error
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int ready_system() noexcept {
        try {
            return awaits_system().wait();
        } catch (const std::system_error&) {
            return 0;
        }
    }
}
