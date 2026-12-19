// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7's rethrown types (package 1481), information.
// A rethrow of an exception_ptr lets out what the captures into it hold, each form both ways: the captured type
// caught under noexcept gives no row, a second type captured or a capture the walk cannot read (a call through a
// pointer, a slot whose address leaves, a field no unit writes) gives one. (a) a local, in the shape of the
// reactor's walk of wakes (Reactor::_sweep: every waiter woken, the first error rethrown after the walk), the
// mutant the coordinator asked for beside it: the same walk with a step that throws a second type; (b) an
// out-parameter another unit fills (src/slots_defs.cxx); (c) a field a helper fills, which a handler calls
// (WakeBatch::_keep_error's shape); (d) a waiter's field another unit writes; (e) a task's wait and co_await,
// through the coroutine call, a local's initializer and spawn; a task the walk cannot trace (a parameter); (f) a
// `throw;` in catch(...) around a thread's construction (E7's table of std: std::system_error), and one whose try
// block lets out nothing; a container's emplace_back of a std::thread under noexcept (the table's line, a row) and of
// an int (no start, none); (g) the channel's close of the library, its first error kept through two parameters and
// rethrown, the wake reaching a start of a class deriving from std::thread (src/slots_start.cxx), through another
// unit's cancel, under noexcept with no handler (a row) and with a handler of std::system_error (none). Each line with an "expect:" comment says what the lint must find on it; a line without
// one must give nothing.
#include "slots_shared.hxx"
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

namespace sgcl::fixture_slots {
    int wake_here(int x) {
        if (x < 0) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        return x;
    }
    int other_here(int x) {
        if (x > 100) throw std::runtime_error("other");
        return x;
    }

    // (a) a local: the reactor's walk of wakes
    struct Slot {
        int dir = 0;
        void interrupt(int d) { (void)wake_here(d); }
        void interrupt_other(int d) { (void)(wake_here(d) + other_here(d)); }
    };
    struct Reactor {
        Slot slots[2];
        void sweep() {
            std::exception_ptr failed;
            for (auto& s : slots) {
                try {
                    s.interrupt(s.dir);
                } catch (...) {
                    if (!failed) failed = std::current_exception();
                }
            }
            if (failed) std::rethrow_exception(failed);
        }
        void sweep_mutant() {  // the mutant: a step of the walk throws a second type
            std::exception_ptr failed;
            for (auto& s : slots) {
                try {
                    s.interrupt_other(s.dir);
                } catch (...) {
                    if (!failed) failed = std::current_exception();
                }
            }
            if (failed) std::rethrow_exception(failed);
        }
        void sweep_unread(int (*step)(int)) {  // a step through a pointer: the capture holds any exception
            std::exception_ptr failed;
            try {
                (void)step(1);
            } catch (...) {
                failed = std::current_exception();
            }
            if (failed) std::rethrow_exception(failed);
        }
    };
    int swept(Reactor& r) noexcept {
        try {
            r.sweep();  // expect: none: the walk rethrows std::system_error, its handler takes it
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int swept_mutant(Reactor& r) noexcept {
        try {
            r.sweep_mutant();  // expect: E7: std::runtime_error rethrown past the handler of std::system_error
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int swept_unread(Reactor& r, int (*step)(int)) noexcept {
        try {
            r.sweep_unread(step);  // expect: E7: a capture around a call through a pointer: any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int local_escapes(void (*stash)(std::exception_ptr*)) noexcept {
        std::exception_ptr failed;
        stash(&failed);
        try {
            if (failed) std::rethrow_exception(failed);  // expect: E7: the slot's address left: any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // (b) an out-parameter another unit fills
    int out_param() noexcept {
        std::exception_ptr failed;
        fill(failed);
        try {
            if (failed) std::rethrow_exception(failed);  // expect: none: fill captures std::system_error alone
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int out_param_other() noexcept {
        std::exception_ptr failed;
        fill_other(failed);
        try {
            if (failed) std::rethrow_exception(failed);  // expect: E7: fill_other captures std::runtime_error too
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // (c) a field a helper fills, which a handler calls
    class Batch {
    public:
        void run() {
            try {
                (void)wake_here(1);
            } catch (...) {
                keep();
            }
        }
        void finish() {
            if (error) std::rethrow_exception(error);
        }

    private:
        void keep() noexcept {
            if (!error) error = std::current_exception();
        }
        std::exception_ptr error;
    };
    class OtherBatch {
    public:
        void run() {
            try {
                (void)(wake_here(1) + other_here(2));
            } catch (...) {
                keep();
            }
        }
        void finish() {
            if (error) std::rethrow_exception(error);
        }

    private:
        void keep() noexcept {
            if (!error) error = std::current_exception();
        }
        std::exception_ptr error;
    };
    int batched() noexcept {
        Batch b;
        b.run();
        try {
            b.finish();  // expect: none: the helper keeps what reached run's handler, std::system_error
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int batched_other() noexcept {
        OtherBatch b;
        b.run();
        try {
            b.finish();  // expect: E7: std::runtime_error reached the handler that calls the helper
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // (d) a waiter's field another unit writes
    int waited() noexcept {
        Waiter w;
        serve(w);
        try {
            if (w.error) std::rethrow_exception(w.error);  // expect: none: serve writes std::system_error alone
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int waited_other() noexcept {
        OtherWaiter w;
        serve_other(w);
        try {
            if (w.error) std::rethrow_exception(w.error);  // expect: E7: serve_other writes std::runtime_error too
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int waited_lonely(const LonelyWaiter& w) noexcept {
        try {
            if (w.error) std::rethrow_exception(w.error);  // expect: E7: a field no unit writes: any exception
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }

    // (e) a task's wait and co_await
    async::task<int> body_one(int x) {
        co_return wake_here(x);
    }
    async::task<int> body_two(int x) {
        co_return wake_here(x) + other_here(x);
    }
    async::task<int> awaits_one() {
        co_return co_await body_one(1);
    }
    async::task<int> awaits_two() {
        co_return co_await body_two(1);
    }
    int task_caught() noexcept {
        try {
            return body_one(1).wait();  // expect: none: the coroutine lets out std::system_error alone
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_second() noexcept {
        try {
            return body_two(1).wait();  // expect: E7: the coroutine lets out std::runtime_error too
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_local() noexcept {
        auto t = body_one(1);
        try {
            return t.wait();  // expect: none: a local's initializer names the coroutine
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_spawned() noexcept {
        try {
            return async::spawn(body_one(1)).wait();  // expect: none: through spawn
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_untraced(async::task<int>& t) noexcept {
        try {
            return t.wait();  // expect: E7: a parameter: the walk cannot name the coroutine, any exception
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_awaited() noexcept {
        try {
            return awaits_one().wait();  // expect: none: co_await of body_one, std::system_error
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_awaited_two() noexcept {
        try {
            return awaits_two().wait();  // expect: E7: co_await of body_two lets out std::runtime_error
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_across() noexcept {
        try {
            return lookup(1).wait();  // expect: none: another unit's coroutine, std::system_error
        } catch (const std::system_error&) {
            return 0;
        }
    }
    int task_across_other() noexcept {
        try {
            return lookup_other(1).wait();  // expect: E7: another unit's coroutine lets out std::runtime_error
        } catch (const std::system_error&) {
            return 0;
        }
    }

    // (f) a `throw;` in catch(...): around a thread's construction (E7's table of std), around nothing that throws
    void start_thread() {
        try {
            std::thread t([] {});
            t.detach();
        } catch (...) {
            throw;
        }
    }
    int started() noexcept {
        try {
            start_thread();  // expect: none: the thread's start throws std::system_error, its handler takes it
        } catch (const std::system_error&) {
            return 0;
        }
        return 1;
    }
    int started_uncaught() noexcept {
        try {
            start_thread();  // expect: E7: std::system_error past the handler of std::logic_error
        } catch (const std::logic_error&) {
            return 0;
        }
        return 1;
    }
    // the table's line where a container of std builds the thread in place; an element of another type is no start
    int keeps_thread(std::vector<std::thread>& ts) noexcept {
        ts.emplace_back([] {});  // expect: E7: the thread's start throws std::system_error under noexcept
        return 1;
    }
    int keeps_count(std::vector<int>& xs) noexcept {
        xs.emplace_back(1);
        return 1;
    }
    // (g) the channel's close (slots_shared.hxx) through another unit's cancel: the start's refusal (a third unit's)
    // through two parameters of a template's members and the cancel's local; caught by a handler of
    // std::system_error, none
    void chan_cancelled(Chan<int>& c) noexcept {
        cancel_chan(c);  // expect: E7: the waiters' wake lets out std::system_error through close's two parameters
    }
    void chan_caught(Chan<int>& c) noexcept {
        try {
            cancel_chan(c);
        } catch (const std::system_error&) {
        }
    }
    int calm(int x) {
        return x + 1;
    }
    int rethrows_nothing() noexcept {
        try {
            (void)calm(1);
        } catch (...) {
            throw;  // expect: none: its try block lets out nothing
        }
        return 1;
    }
}
