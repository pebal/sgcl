//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/event.h>
#include <sgcl/core/detail/park.h>

#include <algorithm>   // std::max (manual_clock::run)
#include <atomic>
#include <cassert>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <thread>      // std::this_thread::sleep_for (manual_clock::run)
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // Time, the way Go has it: `co_await sleep(d)` suspends a task for d,
    // `co_await sleep_until(t)` until a point; `after(d)` is a channel
    // that gets one signal after d, then is closed, `at(t)` the same at
    // a point; `tick(d)` a channel that gets a signal every d until it is
    // closed (a tick nobody has taken yet is dropped, not queued), its
    // first tick alignable to a point; and `timeout(d, f)` is a case of a
    // select (select.h), served after d. Under them one timer thread with
    // a heap of timers, asleep until the earliest is due; a timer is a
    // managed object held by a root_ptr in the heap, so what it points to
    // (a frame, a channel) lives while the timer does.
    //
    // The time is read in one place, `clock::now()` (core/clock.h): the
    // steady clock, unless a test has installed a manual_clock (below),
    // whose time moves only when the test advances it, every timer due
    // firing then, in order, with no real waiting.
    //
    // A span of time is sgcl::duration (core/duration.h), a point
    // sgcl::time_point (core/clock.h), the steady clock's.

    namespace detail {
        class Timers;
        SGCL_API Timers& timers_instance();
        SGCL_API void timer_cancelled() noexcept;

        struct Timer {
            time_point when;
            duration period = duration::zero();         // a tick: fired again every period
            tracked_ptr<FrameWord> frame;               // a sleep: the coroutine to resume
            tracked_ptr<void> keep;                     // an after, a tick or a call: the object that holds the channel or is called, alive while the timer is
            ChannelState<void>* ch = nullptr;                // the channel to signal, inside it: a raw word read by the timers' thread, its object kept by `keep` in this Timer for as long as the Timer is (RULES 3.5)
            void (*fire)(void*) = nullptr;              // a call: run on the timer's thread with `keep` (a stop_source's deadline, a timeout's), or with what `weak` holds
            weak_ptr<void> weak;                        // a call on an object the timer does not keep alive (a descriptor's deadline): skipped once the object is gone
            bool weakly = false;                        // the call is on `weak`
            atomic<bool> cancelled = {false};           // by its owner (a race its task won): not fired, swept out of the heap with the closed ones
            uint8_t shard = 0;                          // the heap it lives in (Timers), for the count of the cancelled
            uint32_t place = UINT32_MAX;                // its index in that heap, under the heap's lock (Timers::move_earlier); UINT32_MAX: in none
        };

        // Called by the timer thread between its pass over the heaps and
        // its sleep, when set: a test's way to make an add at that moment
        SGCL_API extern constinit std::atomic<void (*)()> timers_test_hook;

        // Asked by the start of the timer thread before the thread is
        // made, when set: a test's way to have the start fail as
        // std::thread's does, as scheduler_start_test_hook does for the
        // workers. True refuses the thread, and the start throws the
        // std::system_error a refused thread gives; the hook itself throws
        // nothing (DESIGN 1500)
        SGCL_API extern constinit std::atomic<bool (*)() noexcept> timers_start_test_hook;

        // The jobs of the blocking pool queued or running, set by the pool
        // when it is first used (blocking.h, which includes this header):
        // what manual_clock::run waits for before it moves the time, since
        // a job is work no worker shows
        SGCL_API extern constinit std::atomic<size_t (*)()> blocking_pending_hook;

        // The timers' state (shards, the thread, its sleep): the library's,
        // src/async/timer_state.h (DESIGN 574)

        // The singleton: its destruction at exit ends the runtime first
        // (scheduler.h: runtime_exit)
        SGCL_API Timers& timers_instance();

        // A timer cancelled by its owner, counted in its shard for the sweep
        // in add(); without the timer at hand (a timeout case's channel
        // closed), in the calling thread's shard (Timers::cancelled)
        SGCL_API void timer_cancelled() noexcept;
        SGCL_API void timer_cancelled(const Timer& t) noexcept;

        // A timer into the heaps (Timers::add)
        SGCL_API void timers_add(root_ptr<Timer> t);

        // The clock changed; the earliest point a timer is armed for
        // (Timers::clock_changed, Timers::earliest: manual_clock)
        SGCL_API void timers_clock_changed();
        SGCL_API time_point timers_earliest();

        // A timer on a channel: one signal at `when` and the close (period
        // zero), or a signal at `when` and every period after until the
        // channel is closed
        SGCL_API void add_timer(time_point when, duration period, const tracked_ptr<void>& keep, ChannelState<void>* ch);

        SGCL_INLINE_HOT void add_timer(duration d, duration period, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
            add_timer(clock::now() + d, period, keep, ch);
        }

        // A call at `when`, on the timer's thread, with the object kept:
        // what does more than a channel can (a stop_source's deadline:
        // the close and the children in one step, so that the stop is
        // requested before anyone woken by it looks)
        SGCL_API tracked_ptr<Timer> add_timer(time_point when, const tracked_ptr<void>& keep, void (*fire)(void*));

        // The same on an object the timer does not keep alive: the call made
        // only if the object is still there when the time comes (a
        // descriptor's deadline, whose timer outlives its waits: a timer
        // that kept it would keep an abandoned connection, and its
        // descriptor number, until the deadline)
        SGCL_API tracked_ptr<Timer> add_weak_timer(time_point when, const weak_ptr<void>& target, void (*fire)(void*));

        SGCL_INLINE_HOT tracked_ptr<Timer> add_timer(duration d, const tracked_ptr<void>& keep, void (*fire)(void*)) {
            return add_timer(clock::now() + d, keep, fire);
        }

        // A sleep: the frame resumed at `when`
        SGCL_INLINE_HOT void add_sleep(time_point when, const tracked_ptr<FrameWord>& frame) {
            root_ptr<Timer> t = make_tracked<Timer>();
            t->when = when;
            t->frame = frame;
            timers_add(std::move(t));
        }

        // The workers idle: no task ready, none running, every worker
        // asleep (or no scheduler): every task has reached its next wait.
        // What manual_clock::advance waits for on either side of the move,
        // so that a task woken by a timer arms its next one before the
        // advance returns; a task that waits by spinning, or a thread
        // that blocks a worker, holds the advance
        SGCL_API void wait_for_idle_workers() noexcept;
    }

    // The clock of a test: installed, it stops the module's time at the
    // steady clock's now (and time::now(), the wall time, with it), and
    // moves it only by `advance(d)`, which fires
    // every timer due by then, in order, and returns when the tasks they
    // woke have run to their next waits. A sleep of thirty seconds
    // completes in microseconds of wall time, a tick fires the number of
    // times the advance covers (coalesced to the one the channel holds
    // when nobody receives in between), a timeout case and a deadline
    // fire when the time comes. One installed at a time; the destructor
    // uninstalls, and the steady clock is the time again: a timer armed
    // under the manual clock and not yet due keeps its point, which the
    // steady clock reaches later, since the manual time started from it.
    class manual_clock {
    public:
        manual_clock() = default;
        manual_clock(const manual_clock&) = delete;
        manual_clock& operator=(const manual_clock&) = delete;

        SGCL_INLINE_HOT ~manual_clock() {
            uninstall();
        }

        // The module's time this clock's, from the steady clock's now
        // noexcept, as the rest: a std::mutex and a std::condition_variable
        // of the timer thread fail only when misused (a lock taken twice),
        // which the module never does
        SGCL_API void install() noexcept;

        // The steady clock the time again
        SGCL_INLINE_HOT void uninstall() noexcept {
            if (_installed) {
                _installed = false;
                detail::manual_clock_installed.store(false, std::memory_order_release);
                detail::timers_clock_changed();
            }
        }

        SGCL_INLINE_HOT bool installed() const noexcept {
            return _installed;
        }

        // The time as this clock has it
        SGCL_INLINE_HOT time_point now() const noexcept {
            assert(_installed);
            return time_point(time_point::duration(detail::manual_clock_now.load(std::memory_order_acquire)));
        }

        // The time forward by d: the timers due by then fired, the tasks
        // they woke run to their next waits; from a thread that is not a
        // worker, since it waits for the workers to be idle
        SGCL_INLINE_HOT void advance(duration d) noexcept {
            advance_to(now() + d);
        }

        // The time forward to t (never back)
        SGCL_API void advance_to(time_point t) noexcept;

        // t run to its end on this thread, the time moved for it (Go's
        // synctest, tokio's paused clock that advances by itself): the
        // tasks started already reach their waits, t starts, and whenever
        // every task waits (the workers idle) and the blocking pool has
        // no job, the time jumps to the earliest timer, which fires. A
        // minute of timeouts and delays is a few jumps. t's value, or what
        // it threw rethrown. With no timer and no job left, what may still
        // end t is outside the workers (a real socket, another thread):
        // the call waits for it in real time, as t.wait() would. From a
        // thread that is not a worker, as advance
        template<class T>
        T run(task<T> t) {
            assert(!detail::on_worker() && "run(t) blocks the worker: co_await t from a task");
            _drive(t);
            return std::move(t.wait());
        }

        SGCL_API void run(task<> t);

    private:
        // t awaited (started by the await when it was not yet), its value
        // and what it threw left in it for its wait: the task's own awaiter
        // waits, its result is never taken (await_resume would move the
        // value out, and run() returned what the move left: an empty
        // vector, a long string's empty husk)
        template<class Task>
        struct _DoneOnly {
            decltype(std::declval<Task&>().operator co_await()) awaiter;

            bool await_ready() const noexcept {
                return awaiter.await_ready();
            }

            template<class P>
            std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) {   // the task's own: it may start by a transfer (coroutine.h: task::awaiter)
                return awaiter.await_suspend(h);
            }

            void await_resume() const noexcept {
            }
        };

        template<class Task>
        static task<> _awaited(Task& t) {
            try {
                co_await _DoneOnly<Task>{t.operator co_await()};
            } catch (...) {
            }
        }

        template<class Task>
        void _drive(Task& t) {
            assert(_installed);
            detail::wait_for_idle_workers();   // what was started before t (a server) reaches its waits first
            task<> watched = _awaited(t);
            (void)watched.spawn();
            for (;;) {
                detail::wait_for_idle_workers();
                if (watched.done()) {
                    return;
                }
                auto jobs = detail::blocking_pending_hook.load(std::memory_order_acquire);
                auto next = detail::timers_earliest();
                if ((jobs && jobs() != 0) || next == time_point::max()) {
                    sgcl::detail::parked([&] { std::this_thread::sleep_for(std::chrono::microseconds(50)); });   // a job of the pool, or nothing armed: the real time is what passes
                    continue;
                }
                advance_to(std::max(next, now()));
            }
        }

        bool _installed = false;
    };

    // `co_await sgcl::async::sleep(d)`: the task suspended for d, no thread held;
    // `sgcl::async::sleep(d).wait()` blocks the thread, through the clock
    class [[nodiscard]] sleep {
    public:
        SGCL_INLINE_HOT explicit sleep(duration d) noexcept
        : _d(d) {
        }

        SGCL_INLINE_HOT bool await_ready() const noexcept {
            return _d <= duration::zero();
        }

        template<class P>
        SGCL_INLINE_HOT void await_suspend(std::coroutine_handle<P> h) {
            detail::add_sleep(clock::now() + _d, detail::frame_of(h));
        }

        SGCL_INLINE_HOT void await_resume() const noexcept {
        }

        void wait() const;

    private:
        duration _d;
    };

    // `co_await sgcl::async::sleep_until(t)`: the task suspended until t, a point
    // of the module's clock; `sgcl::async::sleep_until(t).wait()` blocks the thread
    class [[nodiscard]] sleep_until {
    public:
        SGCL_INLINE_HOT explicit sleep_until(time_point t) noexcept
        : _t(t) {
        }

        SGCL_INLINE_HOT bool await_ready() const noexcept {
            return _t <= clock::now();
        }

        template<class P>
        SGCL_INLINE_HOT void await_suspend(std::coroutine_handle<P> h) {
            detail::add_sleep(_t, detail::frame_of(h));
        }

        SGCL_INLINE_HOT void await_resume() const noexcept {
        }

        void wait() const;

    private:
        time_point _t;
    };

    namespace detail {
        // The channels of signals under after, at and tick: one signal (or
        // one per period) and, for a single one, the close
        SGCL_INLINE_HOT tracked_ptr<ChannelState<void>> after_state(duration d) {
            tracked_ptr<ChannelState<void>> ch = make_linked_state<void>(1);
            add_timer(d, duration::zero(), ch, ch.get());
            return ch;
        }

        SGCL_INLINE_HOT tracked_ptr<ChannelState<void>> at_state(time_point t) {
            tracked_ptr<ChannelState<void>> ch = make_linked_state<void>(1);
            add_timer(t, duration::zero(), ch, ch.get());
            return ch;
        }
    }

    // An event set after d (event.h: `co_await async::after(d)`,
    // `async::after(d).wait()`, `.on_set(f)` in a select)
    SGCL_INLINE_HOT event after(duration d) {
        return detail::EventAccess::make(detail::after_state(d));
    }

    // An event set at t (at once, for a t that has passed)
    SGCL_INLINE_HOT event at(time_point t) {
        return detail::EventAccess::make(detail::at_state(t));
    }

    // A channel that gets a signal every d until it is closed; a tick
    // nobody has taken yet is dropped (the channel holds one). A period
    // of zero or less never ticks, as Go's time.Tick gives a nil channel
    // for it: no timer is armed (a timer of period zero is a single
    // signal and the close, and one of a negative period would be due
    // again before the time it fired at, the timer thread firing it for
    // good)
    SGCL_INLINE_HOT channel<void> tick(duration d) {
        tracked_ptr<detail::ChannelState<void>> ch = detail::make_linked_state<void>(1);
        if (d > duration::zero()) {
            detail::add_timer(d, d, ch, ch.get());
        }
        return detail::ChannelAccess::make(std::move(ch));
    }

    // The same with the first tick at `first` (a whole second, say), then every d
    SGCL_INLINE_HOT channel<void> tick(duration d, time_point first) {
        tracked_ptr<detail::ChannelState<void>> ch = detail::make_linked_state<void>(1);
        if (d > duration::zero()) {
            detail::add_timer(first, d, ch, ch.get());
        }
        return detail::ChannelAccess::make(std::move(ch));
    }

    // A thread's sleep goes through a timer, so that the manual clock
    // serves it as it serves a task's; a d of zero or less, or a point
    // that has passed, does not block
    SGCL_INLINE_HOT void sleep::wait() const {
        assert(!detail::on_worker() && "wait() blocks the worker: co_await sleep(d) from a task");
        if (_d > duration::zero()) {
            (void)detail::after_state(_d)->receive().wait();
        }
    }

    SGCL_INLINE_HOT void sleep_until::wait() const {
        assert(!detail::on_worker() && "wait() blocks the worker: co_await sleep_until(t) from a task");
        if (_t > clock::now()) {
            (void)detail::at_state(_t)->receive().wait();
        }
    }

    template<class F>
    class timeout_case;

    template<class F>
    auto timeout(duration d, F f);

    template<class F>
    auto timeout(time_point t, F f);

    // A case of a select served after d: `timeout(1s, [&] { ... })`. Made
    // by timeout() alone, over the timer's channel it keeps
    template<class F>
    class timeout_case
    : public decltype(std::declval<detail::ChannelState<void>&>().on_receive(std::declval<F>())) {
        using Base = decltype(std::declval<detail::ChannelState<void>&>().on_receive(std::declval<F>()));
    public:
        SGCL_INLINE_HOT timeout_case(timeout_case&& o) noexcept
        : Base(std::move(o))
        , _keep(std::move(o._keep)) {
            o._keep = nullptr;   // a tracked_ptr moved is copied: the source let go of, or its destructor would cancel the timer
        }

        timeout_case(const timeout_case&) = delete;

        // The case gone before its time (the select served by another
        // case, the usual end of a select with a timeout in a loop): the
        // timer cancelled, its channel closed, so that the heap does not
        // keep a timer per select until the deadline (a select loop with
        // a timeout of an hour retained 0.75 KB per iteration, measured).
        // noexcept, as a destructor is, and the close cannot throw here:
        // its one throw is a wake's start of the workers, and it wakes
        // nobody. The channel is the case's own (timeout() made it), and
        // its one waiter is the select the case was in, which has ended
        // before the case goes (served or cancelled: no claim succeeds);
        // the timer only sends on it. Run by the sweep, a channel that dies
        // with the case is left alone (README, rule 5)
        SGCL_INLINE_HOT ~timeout_case() {
            if (_keep && !detail::dies_in_sweep(_keep.get()) && !_keep->closed()) {
                _keep->close();   // rules-lint: ok the case's own channel, whose one waiter, the select, has ended (above): it wakes nobody
                detail::timer_cancelled();
            }
        }

    private:
        template<class G>
        friend auto timeout(duration d, G f);

        template<class G>
        friend auto timeout(time_point t, G f);

        SGCL_INLINE_HOT timeout_case(tracked_ptr<detail::ChannelState<void>> ch, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
        : Base(ch->on_receive(std::move(f)))
        , _keep(std::move(ch)) {
        }

        tracked_ptr<detail::ChannelState<void>> _keep;   // the channel lives while the case does
    };

    template<class F>
    SGCL_INLINE_HOT auto timeout(duration d, F f) {
        return timeout_case<F>(detail::after_state(d), std::move(f));
    }

    // The same at a point: `timeout(deadline, f)`
    template<class F>
    SGCL_INLINE_HOT auto timeout(time_point t, F f) {
        return timeout_case<F>(detail::at_state(t), std::move(f));
    }
}
