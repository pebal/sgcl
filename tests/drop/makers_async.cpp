//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's makers of core and async (tests/drop/row.h): each a
// live object holding what it holds (a task parked on it, an armed timer),
// kept through the context, the program's object held back where the
// object can hold a value of the program's.
#include <tests/drop/makers.h>

#include <sgcl/async/broadcast.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/delay_queue.h>
#include <sgcl/async/event.h>
#include <sgcl/async/executor.h>
#include <sgcl/async/pool.h>
#include <sgcl/async/rate_limiter.h>
#include <sgcl/async/signal.h>
#include <sgcl/async/timer.h>
#include <sgcl/async/watch.h>

#include <chrono>
#include <csignal>

using namespace sgcl;

namespace {
    using back_ptr = tracked_ptr<void>;

    async::task<> receive_from(async::channel<back_ptr> ch) {
        (void)co_await ch.receive();
    }

    async::task<> send_to(async::channel<back_ptr> ch, back_ptr v) {
        (void)co_await ch.send(std::move(v));
    }

    async::task<> receive_from_queue(async::delay_queue<back_ptr> q) {
        (void)co_await q.receive();
    }

    async::task<> wait_changed(typename async::watch<back_ptr>::receiver r) {
        (void)co_await r.changed();
    }

    async::task<> receive_all(typename async::broadcast<back_ptr>::subscription s) {
        while (co_await s.receive()) {
        }
    }

    async::task<> wait_event(async::event e, back_ptr keep) {
        co_await e;
        (void)keep;
    }

    async::task<> get_one(async::pool<back_ptr> p) {
        auto lease = co_await p.get();
        (void)lease;
    }
}

namespace drop_makers {
    // A channel of ticks every hour, dropped open: its timer holds it until
    // the channel is closed (docs/sgcl/async/tick.md)
    void async_tick(drop::ctx& c) {
        c.keep(async::tick(std::chrono::hours(1)));
    }

    // A channel of SIGUSR2's deliveries, dropped: the registration holds it
    // until reset_signals or ignore_signals (docs/sgcl/async/signals.md);
    // the module's thread made by the warm-up
    void async_signals(drop::ctx& c) {
        c.keep(async::signals({SIGUSR2}));
    }

    // A rendezvous channel with a task parked on it: in the cycle case a
    // sender of the program's object, else a receiver
    void async_channel(drop::ctx& c) {
        async::channel<back_ptr> ch;
        if (auto b = c.back()) {
            async::go(send_to(ch, b));
        } else {
            async::go(receive_from(ch));
        }
        c.keep(ch);
    }

    // A delay queue with an element due in an hour (its timer armed) and a
    // task waiting to receive
    void async_delay_queue(drop::ctx& c) {
        async::delay_queue<back_ptr> q;
        (void)q.insert(c.back(), std::chrono::hours(1));
        async::go(receive_from_queue(q));
        c.keep(q);
    }

    // A watch with a receiver's task waiting for a change; its value the
    // program's object in the cycle case
    void async_watch(drop::ctx& c) {
        async::watch<back_ptr> w(c.back());
        async::go(wait_changed(w.subscribe()));
        c.keep(w);
    }

    // A broadcast with a subscription's task waiting; the ring holds the
    // program's object in the cycle case
    void async_broadcast(drop::ctx& c) {
        auto& b = c.make<async::broadcast<back_ptr>>(size_t(4));
        async::go(receive_all(b.subscribe()));
        if (auto back = c.back()) {
            (void)b.send(back);
        }
    }

    // A pool of one with its resource out (a lease kept with the pool) and
    // a task waiting for the next; its function made with the program's
    // object in the cycle case
    void async_pool(drop::ctx& c) {
        async::pool<back_ptr> p([b = c.back()] { return b; }, async::pool_options{.max_size = 1});
        auto lease = p.get().wait();
        if (!lease) {
            return;
        }
        async::go(get_one(p));
        c.keep(std::move(*lease));
        c.keep(p);
    }

    // An executor with a task queued that never ran (no run() on it)
    void async_executor(drop::ctx& c) {
        auto e = make_tracked<async::executor>();
        async::event never;
        async::go(wait_event(never, c.back()), *e);
        c.keep(tracked_ptr<async::executor>(std::move(e)));
    }

    // A reservation of a token that waits for its time (a rate of one an
    // hour, the burst taken first)
    void async_rate_limiter_reservation(drop::ctx& c) {
        async::rate_limiter limiter(std::chrono::hours(1), 1);
        auto first = limiter.reserve(1);
        auto r = limiter.reserve(1);
        c.keep(std::move(first));
        c.keep(limiter);
        c.keep(std::move(r));
    }

    // A started task parked on an event only its own frame holds
    void async_task(drop::ctx& c) {
        async::event e;
        auto t = async::spawn(wait_event(e, c.back()));
        c.keep(std::move(t));
    }
}
