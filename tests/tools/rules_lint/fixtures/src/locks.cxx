// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W7 (package 1437), information, a guard on a mutex
// that is a member of a record held across a call that takes the same member again (package 1433's self-deadlocks
// of ssh, cut from the tree at 307442f92 and reduced):
// (a) _close_task's CLOSE posted under the channel's lock: post -> _flush_now -> _start_out, whose body lies in
//     src/locks_defs.cxx, -> _out_done -> fail_with, which takes every channel's lock: a row across the two units;
// (b) client::run closing the channel of a refused exec under the channel's lock: close_channel takes it first;
// the tip's fixed forms (the failure handed to a task, the close after the lock's scope) give none, nor do a lock
// let go of before the call (its scope, unlock(), a plain unlock(), an unlock() earlier in the call's own branch,
// a guard let go of in a branch that takes the member again there, a release right after a case label for the rest
// of its case), two different members, a lock the callee does
// not take (answer_global's _slots_m), a deferred guard, a coroutine called and not awaited; an async::mutex held
// across a co_await of a task that takes it again is listed, as are two objects of one type in a fixed order (marked)
// and a member's lock() held to its unlock() across a call, and a call under a case or default label after another
// case's release (the review of round 0, D1), and a guard adopting a lock try_lock() took (D3). Each line with an "expect:" comment says what the lint
// must find on it; a line without one must give nothing.
#include "../sgcl/fixture/locks.hxx"

#include <sgcl/async/mutex.h>

namespace sgcl::fixture_w7 {
    // (a) conn.h:1402 at 307442f92: our CLOSE posted under the channel's lock, so that no window adjust follows it
    async::task<void> close_task(Conn* self, Channel* c) {
        std::lock_guard<std::mutex> g(c->m);
        if (c->close_out) {
            co_return;
        }
        c->close_out = true;
        self->post(c->remote_id);  // expect: W7: across the units, the refused write's branch
    }

    // (b) client.cpp:1024 and 1051 at 307442f92: a refused exec's channel closed under its lock
    void run(Conn* conn, Channel* c, bool refused) {
        std::lock_guard<std::mutex> g(c->m);
        if (refused) {
            conn->close_channel(c);  // expect: W7: close_channel takes c->m first thing
        }
    }

    // the tip's forms: the refusal noted under the lock, the channel closed after its scope
    void run_fixed(Conn* conn, Channel* c, bool refused) {
        bool close = false;
        {
            std::lock_guard<std::mutex> g(c->m);
            close = refused;
        }
        if (close) {
            conn->close_channel(c);  // expect: none: the lock's scope ended
        }
    }
    // the failure handed to a task, which runs it with no caller's lock held
    async::task<void> close_task_fixed(FixedConn* self, Channel* c) {
        std::lock_guard<std::mutex> g(c->m);
        c->close_out = true;
        self->post(c->remote_id);  // expect: none: _fail_soon's task runs fail_with later
        co_return;
    }

    // a lock let go of before the call on every path
    void unlocked_first(Conn* conn, Channel* c) {
        std::unique_lock<std::mutex> g(c->m);
        c->closing = true;
        g.unlock();
        conn->close_channel(c);  // expect: none: unlocked
    }
    void plain_unlocked_first(Conn* conn, Channel* c) {
        c->m.lock();
        c->closing = true;
        c->m.unlock();
        conn->close_channel(c);  // expect: none: unlocked
    }
    void plain_held(Conn* conn, Channel* c) {
        c->m.lock();
        conn->close_channel(c);  // expect: W7: lock() to its unlock()
        c->m.unlock();
    }
    void unlocked_in_a_branch(Conn* conn, Channel* c, bool now) {
        std::unique_lock<std::mutex> g(c->m);
        if (now) {
            g.unlock();
        }
        conn->close_channel(c);  // expect: W7: not let go of on every path
    }
    // let go of in a branch, the call after it in the same branch (async::semaphore::_cancel's form)
    void unlocked_then_closed(Conn* conn, Channel* c, bool now) {
        c->m.lock();
        if (now) {
            c->m.unlock();
            conn->close_channel(c);  // expect: none: let go of before it in its block
            return;
        }
        c->m.unlock();
    }
    // a guard let go of in a branch and the member taken again there (the mqtt broker's share, in order)
    void retaken_in_a_branch(Channel* c, bool again) {
        std::unique_lock<std::mutex> g(c->m);
        if (again) {
            g.unlock();
            std::lock_guard<std::mutex> g2(c->m);  // expect: none: the first let go of in this block
            c->closing = true;
        }
    }
    // a switch: a release under one label ends the hold up to the next label, never for the cases after it (the
    // review of round 0, D1: two self-deadlocks the first reading did not list)
    void switched(Conn* conn, Channel* c, int k) {
        c->m.lock();
        switch (k) {
            case 0:
                c->closing = true;
                c->m.unlock();
                return;
            case 1:
                conn->close_channel(c);  // expect: W7: case 1 is reached holding c->m
                break;
        }
        c->m.unlock();
    }
    void switched_guard(Conn* conn, Channel* c, int k) {
        std::unique_lock<std::mutex> g(c->m);
        switch (k) {
            case 0:
                c->closing = true;
                g.unlock();
                return;
            default:
                conn->close_channel(c);  // expect: W7: default is reached holding c->m
                return;
        }
    }
    void switch_released_first(Conn* conn, Channel* c, int k) {
        c->m.lock();
        switch (k) {
            case 0:
                c->m.unlock();
                conn->close_channel(c);  // expect: none: let go of right after its label
                return;
            case 1:
                conn->close_channel(c);  // expect: W7: the release of case 0 ends at this label
                return;
        }
        c->m.unlock();
    }
    // try_lock(), then a guard adopting it: read as a hold (the review of round 0, D3)
    void adopted(Conn* conn, Channel* c) {
        if (c->m.try_lock()) {
            std::lock_guard<std::mutex> g(c->m, std::adopt_lock);
            conn->close_channel(c);  // expect: W7: the adopting guard holds c->m
        }
    }
    void deferred(Conn* conn, Channel* c) {
        std::unique_lock<std::mutex> g(c->m, std::defer_lock);
        conn->close_channel(c);  // expect: none: a deferred guard takes nothing
    }

    // two different members of one record
    void other_member(Conn* conn, Channel* c) {
        std::lock_guard<std::mutex> g(c->other);
        conn->close_channel(c);  // expect: none: close_channel takes m, not other
    }
    void counts_under_m(Conn* conn, Channel* c) {
        std::lock_guard<std::mutex> g(c->m);
        conn->count_other(c);  // expect: none: count_other takes other
    }
    // conn.h:881: an answer posted under _slots_m, which fail_with does not take
    void answer_global(Conn* conn, int answer) {
        std::lock_guard<std::mutex> g(conn->_slots_m);
        conn->post(answer);  // expect: none
    }

    // a lambda called under the lock: followed into its body
    void through_a_lambda(Conn* conn, Channel* c) {
        std::lock_guard<std::mutex> g(c->m);
        [&] { conn->close_channel(c); }();  // expect: W7
    }

    // two objects of one type in a fixed order: one key, no deadlock
    void two_channels(Channel* first, Channel* second) {
        std::lock_guard<std::mutex> a(first->m);
        // rules-lint: ok two channels, the first always before the second (the fixture's fixed order)
        std::lock_guard<std::mutex> b(second->m);  // expect: W7/marked
        first->remote_id = second->remote_id;
    }

    // an async::mutex held across a co_await of a task that takes it again
    struct Writer {
        async::mutex w;
        int n = 0;
    };
    async::task<void> takes_w(Writer* x) {
        auto g = co_await x->w.scoped_lock();
        ++x->n;
    }
    async::task<void> writes_twice(Writer* x) {
        auto g = co_await x->w.scoped_lock();
        co_await takes_w(x);  // expect: W7: the awaited task runs now and waits for its own caller
    }
    async::task<void> starts_one(Writer* x) {
        auto g = co_await x->w.scoped_lock();
        async::go(takes_w(x));  // expect: none: a task started runs later, after the lock
    }
}
