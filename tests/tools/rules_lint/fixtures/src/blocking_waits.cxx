// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W6 (DESIGN 1234), a thread's waiting form called in
// a coroutine's body, on the real headers of async: an operation's wait(), the wait() of a task, a promise, an event,
// a sleep and a select (one with an otherwise case never waits), the Lockable lock() and lock_shared() of async's
// mutexes and a std guard made over one (not a deferred one), a condition variable's wait over a lock, a range-for
// over a channel, a method x of a library class that has async_x (its own or a base's; net::connection's close_write
// beside async_close_write, the review of package 1234's D1); none for the awaited forms,
// a close with no async_close, a lambda that is no coroutine, a function that is no coroutine. A coroutine lambda is
// read, and a template's coroutine in its instantiation. Each line with an "expect:" comment says what the lint must
// find on it; a line without one must give nothing.
#include <sgcl/async/channel.h>
#include <sgcl/async/condition_variable.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/select.h>
#include <sgcl/async/shared_mutex.h>
#include <sgcl/async/timer.h>
#include <sgcl/net/connection.h>

#include <chrono>
#include <mutex>
#include <shared_mutex>

namespace sgcl::fixture_w6 {
    // a class of the library with both forms of an operation
    struct Stream {
        int read() const {
            return 1;
        }
        async::task<int> async_read() const {
            co_return 1;
        }
        void close() const {
        }
    };
    struct Derived : Stream {};

    async::task<int> receives(async::channel<int> ch) {
        auto v = ch.receive().wait();  // expect: W6: an operation's wait
        co_return v.value_or(0);
    }

    async::task<> awaits(async::channel<int> ch) {
        (void)co_await ch.receive();  // expect: none: awaited
    }

    async::task<> locks(async::mutex m) {
        m.lock();  // expect: W6
        m.unlock();
        {
            std::lock_guard<async::mutex> g(m);  // expect: W6: the guard's constructor locks
        }
        {
            std::unique_lock<async::mutex> g(m, std::defer_lock);  // expect: none: deferred
        }
        {
            std::unique_lock<async::mutex> g(m);  // expect: W6
        }
        auto g = co_await m.scoped_lock();  // expect: none: awaited
    }

    async::task<> shares(async::shared_mutex* sm) {
        sm->lock_shared();  // expect: W6
        sm->unlock_shared();
        {
            std::shared_lock<async::shared_mutex> g(*sm);  // expect: W6
        }
        co_return;
    }

    async::task<> completions(async::task<int> t, async::promise<int> p, async::event e) {
        (void)t.wait();  // expect: W6: a task's
        (void)p.wait();  // expect: W6: a promise's
        e.wait();        // expect: W6: an event's
        co_await e;      // expect: none: awaited
    }

    async::task<> sleeps() {
        async::sleep(std::chrono::milliseconds(1)).wait();     // expect: W6
        co_await async::sleep(std::chrono::milliseconds(1));   // expect: none: awaited
    }

    async::task<> selects(async::channel<int> ch) {
        (void)async::select(ch.on_receive([](optional<int>) {})).wait();  // expect: W6
        (void)async::select(ch.on_receive([](optional<int>) {}), async::otherwise([] {})).wait();  // expect: none: never waits
        co_return;
    }

    async::task<> conditions(async::condition_variable* cv, async::mutex m) {
        std::unique_lock<async::mutex> l(m, std::defer_lock);
        cv->wait(l);  // expect: W6: a wait over a lock
        co_return;
    }

    async::task<int> ranges(async::channel<int> ch) {
        int sum = 0;
        for (int v : ch) {  // expect: W6: each step a blocking receive
            sum += v;
        }
        co_return sum;
    }

    async::task<int> pairs(Stream s, Derived d) {
        s.close();                      // expect: none: no async_close
        int n = s.read();               // expect: W6: async_read beside it
        n += d.read();                  // expect: W6: through a base
        n += co_await s.async_read();   // expect: none: awaited
        co_return n;
    }

    async::task<> ends_a_half(net::connection c) {
        (void)c.close_write();                  // expect: W6: async_close_write beside it
        (void)co_await c.async_close_write();   // expect: none: awaited
    }

    // a lambda that is no coroutine is code of its own (it may run on another thread); a coroutine lambda is read
    async::task<int> lambdas(async::channel<int> ch) {
        auto job = [ch] { return ch.receive().wait(); };  // expect: none: no coroutine
        (void)job;
        auto co = [ch]() -> async::task<int> {
            co_return ch.receive().wait().value_or(0);  // expect: W6: a coroutine lambda's
        };
        (void)co;
        co_return 0;
    }

    // a function that is no coroutine: a thread's
    int on_a_thread(async::channel<int> ch) {
        return ch.receive().wait().value_or(0);  // expect: none
    }

    // a template's coroutine, in its instantiation
    template<class T>
    async::task<T> generic(async::channel<T> ch) {
        co_return ch.receive().wait().value_or(T());  // expect: W6
    }

    async::task<int> uses_generic(async::channel<int> ch) {
        co_return co_await generic(ch);
    }
}
