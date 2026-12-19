//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/timer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/timer.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <src/async/timer_state.h>
#include <src/async/thread_memory.h>   // throw_refused_thread (a test's refused start)
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/thread.h>   // sweeping: a sweeping thread never waits for a heap's growth

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace sgcl::inline v1::async {
    namespace detail {
        constinit std::atomic<void (*)()> timers_test_hook = {nullptr};

        constinit std::atomic<bool (*)() noexcept> timers_start_test_hook = {nullptr};

        constinit std::atomic<void (*)()> timers_woken_test_hook = {nullptr};

        constinit std::atomic<void (*)()> timers_pushed_test_hook = {nullptr};

        constinit std::atomic<size_t (*)()> blocking_pending_hook = {nullptr};

        constinit std::atomic<void (*)()> timers_room_test_hook = {nullptr};

        auto Timers::shard_sizes() -> std::vector<size_t> {
            std::vector<size_t> sizes;
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                sizes.push_back(sh.heap.size);
            }
            return sizes;
        }

        auto Timers::shard_room() -> std::vector<size_t> {
            std::vector<size_t> room;
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                room.push_back(sh.heap.slots.size());
            }
            return room;
        }

        auto Timers::earliest() -> time_point {
            time_point e = time_point::max();
            uint64_t mask = _nonempty.load(std::memory_order_acquire);
            while (mask) {
                unsigned s = unsigned(std::countr_zero(mask));
                mask &= mask - 1;
                Shard& sh = _shards[s];
                std::lock_guard lock(sh.m);
                if (sh.heap.size != 0) {
                    e = std::min(e, sh.heap.slots[0]->when);
                }
            }
            return e;
        }

        SGCL_NOINLINE auto Timers::_pass(time_point now) -> time_point {   // a frame of its own below _run's, in the dead stack clear_dead_stack zeroes
            time_point earliest = time_point::max();
            uint64_t mask = _nonempty.load(std::memory_order_seq_cst);   // after the raise of _next: an add's bit it misses comes with an add that lowers _next
            while (mask) {
                unsigned s = unsigned(std::countr_zero(mask));
                mask &= mask - 1;
                Shard& sh = _shards[s];
                std::unique_lock lock(sh.m);
                while (sh.heap.size != 0 && sh.heap.slots[0]->when <= now && sh.heap.slots[0]->when != time_point::max()) {   // a timer at max() never fires: now() + duration::max() saturates to it (Go's when() cuts the same way)
                    if (_due.size == _due.slots.size()) [[unlikely]] {
                        _grow(_due, lock);   // the due heap's roots made with the shard's lock let go of (RULES 3.8): the heap looked at again
                        continue;
                    }
                    _pop_first(sh.heap, _due);   // out of its heap (place: none), where move_earlier no longer finds it
                }
                _trim(sh.heap, sh.heap.size);   // the room past four times what the pass left given back (a shard emptied by firing is swept by no push)
                if (sh.heap.size == 0) {
                    _nonempty.fetch_and(~(uint64_t(1) << s), std::memory_order_relaxed);   // under the lock, the heap found empty: an add pushes under it too
                } else {
                    earliest = std::min(earliest, sh.heap.slots[0]->when);
                }
            }
            const size_t due_peak = _due.size;   // the most the due heap holds in this pass: a tick due again goes back into its own slot
            while (_due.size != 0) {
                // the first due timer to the end of the due heap, where its
                // slot holds it while it fires
                const size_t last = _due.size - 1;
                _due.slots[0].swap(_due.slots[last]);
                _due.size = last;
                if (last != 0) {
                    _sift_down<false>(_due.slots.data(), last, 0);
                }
                root_ptr<Timer>& t = _due.slots[last];
                _fire(t);
                if (t->period != duration::zero() && !t->ch->closed()) {
                    t->when = t->when + t->period;   // saturated: a tick past the end of time stops at max(), which never fires
                    if (t->when <= now && t->when != time_point::max()) {
                        _sift_up<false>(_due.slots.data(), last);   // back into the due heap from its own slot
                        _due.size = last + 1;
                        continue;
                    }
                    earliest = std::min(earliest, t->when);
                    unsigned s = t->shard;
                    Shard& sh = _shards[s];
                    std::unique_lock lock(sh.m);
                    _push(sh, s, t, lock);
                }
                t = nullptr;   // out of the due heap: its slot free again (a tick pushed back holds its shard's slot)
            }
            // The due heap's room past four times what the passes before
            // held (an eighth of their most let go of at every pass; none
            // when nothing is left armed) given back: a burst's room goes at
            // its own pass, while a load whose most due timers come back
            // within five passes keeps its room ((7/8)^5 > 1/2, and a room
            // grown to fit p timers is under 2p): no pass grows and trims in
            // turn for it
            _trim(_due, earliest == time_point::max() ? 0 : _due_recent);
            _due_recent = std::max(due_peak, _due_recent - _due_recent / 8);
            return earliest;
        }

        void Timers::_fire(const root_ptr<Timer>& t) {
            if (t->cancelled.load(std::memory_order_acquire)) {
                return;
            }
            if (t->frame) {
                enqueue(t->frame, false);
            } else if (t->fire) {
                if (!t->weakly) {
                    t->fire(t->keep.get());
                } else if (auto held = t->weak.lock()) {   // held through the call; gone: the timer ran out into nothing
                    t->fire(held.get());
                }
            } else if (t->period != duration::zero()) {
                t->ch->try_send();   // a tick nobody took is dropped
            } else {
                t->ch->close();   // after, at: the event set: set is the close, one event; a wait woken by it finds it set
            }
        }

        SGCL_NOINLINE void Timers::_grow(TimerHeap& h, std::unique_lock<std::mutex>& lock) noexcept {
            const size_t want = std::max(MinRoom, 2 * h.slots.size());
            lock.unlock();
            timers_room_hook();
            std::vector<root_ptr<Timer>> room(want);   // the cells made with the lock let go of: a block of them is a managed allocation
            lock.lock();
            if (room.size() > h.slots.size()) {   // no larger room made meanwhile
                for (size_t i = 0; i < h.size; ++i) {
                    room[i].swap(h.slots[i]);
                }
                h.slots.swap(room);
            }
            // `room` (the old slots or the room made in vain, null roots
            // all) let go of here, under the lock: its cells freed, nothing made
        }

        SGCL_NOINLINE void Timers::_make_room(Shard& sh, std::unique_lock<std::mutex>& lock) noexcept {
            if (sh.growing && !sgcl::detail::sweeping) {
                const uint32_t seen = sh.grown.load(std::memory_order_relaxed);   // under the lock: the growth's end raises it under the lock, so no end is missed
                ++sh.growth_waiters;
                lock.unlock();   // the waiter holds no lock while it waits: a growth waiting for a collection whose sweep arms a timer here finds the lock free
                sgcl::detail::parked([&] { sh.grown.wait(seen, std::memory_order_acquire); });
                lock.lock();
                --sh.growth_waiters;
                return;   // the push looks again: room made, or the heap full again
            }
            const bool mine = !sh.growing;   // false: a sweeping thread's own room beside another's growth
            sh.growing = true;
            _grow(sh.heap, lock);
            if (mine) {
                sh.growing = false;
                sh.grown.fetch_add(1, std::memory_order_release);
                if (sh.growth_waiters != 0) {   // a growth nobody waited for (the common one) wakes nobody: no system call
                    sh.grown.notify_all();
                }
            }
        }

        Timers& timers_instance() {
            struct Instance : Timers {
                ~Instance() {
                    runtime_exit();
                }
            };
            static Instance timers;
            return timers;
        }

        void timer_cancelled() noexcept {
            timers_instance().cancelled();
        }

        void timer_cancelled(const Timer& t) noexcept {
            timers_instance().cancelled(t);
        }

        void timers_add(root_ptr<Timer> t) {
            timers_instance().add(std::move(t));
        }

        void timers_clock_changed() {
            timers_instance().clock_changed();
        }

        time_point timers_earliest() {
            return timers_instance().earliest();
        }

        tracked_ptr<Timer> add_weak_timer_keeping(time_point when, const weak_ptr<void>& target, void (*fire)(void*)) {
            root_ptr<Timer> t = make_tracked<Timer>();
            t->when = when;
            t->weak = target;
            t->weakly = true;
            t->fire = fire;
            tracked_ptr<Timer> handle(t);
            timers_instance().add_keeping(std::move(t));
            return handle;
        }

        tracked_ptr<Timer> add_timer_keeping(time_point when, const tracked_ptr<void>& keep, void (*fire)(void*)) {
            root_ptr<Timer> t = make_tracked<Timer>();
            t->when = when;
            t->keep = keep;
            t->fire = fire;
            tracked_ptr<Timer> handle(t);
            timers_instance().add_keeping(std::move(t));
            return handle;
        }

        tracked_ptr<Timer> add_weak_timer(time_point when, const weak_ptr<void>& target, void (*fire)(void*)) {
            root_ptr<Timer> t = make_tracked<Timer>();
            t->when = when;
            t->weak = target;
            t->weakly = true;
            t->fire = fire;
            tracked_ptr<Timer> handle(t);
            timers_instance().add(std::move(t));
            return handle;
        }
    }

    void manual_clock::install() noexcept {
        assert(!detail::manual_clock_installed.load(std::memory_order_relaxed) && "one manual clock at a time");
        auto start = std::chrono::steady_clock::now().time_since_epoch().count();
        detail::manual_clock_origin.store(start, std::memory_order_relaxed);
        detail::manual_clock_wall_origin.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
        detail::manual_clock_now.store(start, std::memory_order_release);
        detail::manual_clock_installed.store(true, std::memory_order_release);
        detail::timers_instance().clock_changed();
        _installed = true;
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        Timers::~Timers() {
            stop();
#if SGCL_TIMERS_KQUEUE
            if (_kq >= 0) {
                ::close(_kq);
            }
#endif
        }

        void Timers::add(root_ptr<Timer> t) {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::take_timer(t)) [[unlikely]] {
                return;   // the world fires it (src/sim/world.cpp): no timers' thread during a run
            }
#endif
            if (!_started.load(std::memory_order_acquire)) [[unlikely]] {
                if (!_start()) {
                    _refused(*t);
                    return;
                }
            }
            unsigned s = std::min(Scheduler::worker_index(), ShardCount - 1);
            t->shard = uint8_t(s);
            auto when = t->when;
            const tracked_ptr<Timer> held = t;   // the timer for the look after the push, whatever the thread does with it meanwhile
            Shard& sh = _shards[s];
            {
                std::unique_lock lock(sh.m);
                ++sh.added;
                _push(sh, s, t, lock);
            }
            _lower(when);
            if (auto hook = timers_pushed_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();   // tests/async/timer.cpp: a stop between the push and the look after it
            }
            // After the push, the look at the stop's mark (DESIGN 1090): stop()
            // stores _started false before it joins the thread and this look
            // reads it after the push, both sequentially consistent. Read
            // true, the push came before the mark: a timer of the heaps at the
            // stop, which waits for the next start as one not yet due does.
            // Read false, _start() finds the join in progress (the stop starts
            // the thread again at its end; a worker's timer during a
            // scheduler::stop() is deferred), the stop done (started here), or
            // the thread started again meanwhile (nothing to do). A start
            // refused there (std::system_error) cancels the timer before the
            // error reaches the caller: an error means nothing armed, as an
            // add refused before its push (_start). Refused because the
            // program is ending (the push before the stop's mark, the look
            // after the end began): in its heap, never fired, so it is
            // refused as the first look refuses it (_refused: a thread's
            // wait on its channel ends at once; DESIGN 1092)
            if (!_started.load(std::memory_order_seq_cst)) [[unlikely]] {
                if (!_start(held.get()) && runtime_exiting()) {
                    _refused(*held);
                }
            }
        }

        void Timers::add_keeping(root_ptr<Timer> t) {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::take_timer(t)) [[unlikely]] {
                return;   // the world fires it (src/sim/world.cpp): no timers' thread during a run
            }
#endif
            if (!_started.load(std::memory_order_acquire)) [[unlikely]] {
                if (!_start_keeping() && runtime_exiting()) {
                    // The program ending (runtime_exit has begun; the
                    // singleton may be destroyed): no shard touched, never
                    // armed, as add's refusal (scheduler.h: the paths into a
                    // destroyed singleton lock nothing). Only a start the
                    // system refused is let go of: pushed below, for the
                    // next start
                    _refused(*t);
                    return;
                }
            }
            unsigned s = std::min(Scheduler::worker_index(), ShardCount - 1);
            t->shard = uint8_t(s);
            auto when = t->when;
            Shard& sh = _shards[s];
            {
                std::unique_lock lock(sh.m);
                ++sh.added;
                _push(sh, s, t, lock);
            }
            _lower(when);
            if (!_started.load(std::memory_order_seq_cst)) [[unlikely]] {   // the look after the push, as add's
                (void)_start_keeping();
            }
        }

        bool Timers::move_earlier(Timer& t, time_point when) {
            // Under the shard's lock, as an add's push: a pass that looked at
            // the shard before took its lock first, raised _next before
            // that, and the _lower below reads _next after this lock, so it
            // reads the raise or what came after it and lowers what the
            // thread publishes; a pass that looks after finds the new point.
            // The program ending (runtime_exit has begun; the singleton may
            // be destroyed): no lock, nothing moved, true: the timer stays
            // unarmed, as one moved at the end of the program always was
            // (no thread starts again), and its owner adds none (scheduler.h:
            // the paths into a destroyed singleton look at Exiting first)
            if (runtime_exiting()) [[unlikely]] {
                return true;
            }
            Shard& sh = _shards[t.shard];
            {
                std::lock_guard lock(sh.m);
                const uint32_t i = t.place;
                if (i >= sh.heap.size || sh.heap.slots[i].get() != &t || !(when < t.when) || t.cancelled.load(std::memory_order_relaxed)) {
                    return false;
                }
                t.when = when;
                _sift_up(sh.heap.slots.data(), i);
                ++sh.moved;
            }
            if (!_started.load(std::memory_order_seq_cst)) [[unlikely]] {   // after the move, as an add's look after its push (DESIGN 1090)
                if (!_start_keeping()) {
                    // the start refused: moved in its heap, armed for the
                    // next start (as the stop's refused restart leaves its
                    // timers); the program ending since the look above:
                    // moved, never fired (no start succeeds from then on).
                    // Never cancelled here: the
                    // timer was armed by an earlier call of its owner that
                    // succeeded and serves what that call armed (a delay
                    // queue's elements inserted before)
                    return true;
                }
            }
            _lower(when);
            return true;
        }

        void Timers::stop() {
            {
                std::unique_lock lock(_m);
                if (!_running) {
                    return;
                }
                if (_stop) {   // another stop joining the thread (two scheduler::stop() at once): its end awaited, never a second join of the same thread (DESIGN 1090)
                    while (_running && _stop) {
                        sgcl::detail::parked([&] { _settled_cv.wait(lock); });
                    }
                    return;
                }
                _stop = true;
                _started.store(false, std::memory_order_seq_cst);   // the join's mark: an add from here on takes _start(), which finds the join (_running and _stop) and asks for the start at its end (_restart); an add's look after its push reads it (DESIGN 1090)
            }
            _notify();
            _thread.join();
            std::lock_guard lock(_m);
            _running = false;
            _next.store(Never, std::memory_order_seq_cst);
            for (auto& sh : _shards) {   // the ticks whose channel was closed: gone with the thread, their channels with them
                std::lock_guard shard(sh.m);
                _sweep(sh);
            }
            _settled = _epoch;          // an advance waiting for the thread: nothing more will fire
            _settled_cv.notify_all();   // and a second stop waiting for this one's end (they see _running once this lock is let go of)
            if (_restart) {   // a timer armed during the join by a thread that is no worker held by a scheduler::stop(): nothing else would start the thread for it
                _restart = false;
                RuntimeStart starting;
                if (starting) {   // the program ending: never armed, as a refused add's
                    try {
                        _launch();
                    } catch (const std::system_error&) {
                        // the process at its limit of threads: _started stays
                        // false, and the next add or move starts the thread
                        // (its caller gets the error then)
                    }
                }
            }
        }

        size_t Timers::size() {
            size_t n = 0;
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                n += sh.heap.size;
            }
            return n;
        }

        size_t Timers::armed() {
            size_t n = 0;
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                for (size_t i = 0; i < sh.heap.size; ++i) {
                    const root_ptr<Timer>& t = sh.heap.slots[i];
                    n += !t->cancelled.load(std::memory_order_acquire) && !(t->weakly && t->weak.expired())
                         && !(t->ch && t->ch->closed());
                }
            }
            return n;
        }

        auto Timers::held() -> Held {
            Held h;
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                for (size_t i = 0; i < sh.heap.size; ++i) {
                    const root_ptr<Timer>& t = sh.heap.slots[i];
                    h.weak_cells += t->weakly;
                    h.closed_channels += t->ch && t->ch->closed();
                }
            }
            return h;
        }

        auto Timers::counts() noexcept -> Counts {
            Counts c{_thread_counts.sleeps.load(std::memory_order_relaxed), _thread_counts.waits.load(std::memory_order_relaxed),
                     _thread_counts.by_notify.load(std::memory_order_relaxed), _thread_counts.by_point.load(std::memory_order_relaxed),
                     _wake.triggers.load(std::memory_order_relaxed), 0, 0};
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                c.added += sh.added;
                c.moved += sh.moved;
            }
            return c;
        }

        bool Timers::heaps_valid() {
            for (auto& sh : _shards) {
                std::lock_guard lock(sh.m);
                for (size_t i = 0; i < sh.heap.slots.size(); ++i) {
                    const root_ptr<Timer>* h = sh.heap.slots.data();
                    if (i >= sh.heap.size ? bool(h[i]) : (h[i]->place != i || (i > 0 && _later(h[(i - 1) / 2], h[i])))) {
                        return false;   // out of order, out of place, or a slot past the heap holding a timer
                    }
                }
            }
            return true;
        }

        bool Timers::thread_running() noexcept {
            std::lock_guard lock(_m);
            return _running;
        }

        void Timers::clock_changed() {
            std::unique_lock lock(_m);
            if (!_running) {
                return;
            }
            ++_epoch;
            _notify();
            while (_settled != _epoch) {
                sgcl::detail::parked([&] { _settled_cv.wait(lock); });
            }
        }

        void Timers::_lower(time_point when) {
            auto w = _rep(when);
            auto n = _next.load(std::memory_order_seq_cst);
            while (w < n) {
                if (_next.compare_exchange_weak(n, w, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
#if SGCL_TIMERS_KQUEUE
                    if (_kq >= 0) {
                        // Against the thread's store of _wake.asleep and look at
                        // _next (_sleep): one sees the other. One trigger per
                        // sleep: the add that takes _wake.asleep down triggers,
                        // and an add after it, before the thread is asleep
                        // again, makes no call: the thread woken by that
                        // trigger reads _next before it sleeps again (_run),
                        // which holds this add's point (DESIGN 1046)
                        if (_wake.asleep.load(std::memory_order_seq_cst) && _wake.asleep.exchange(false, std::memory_order_seq_cst)) {
                            _wake.triggers.fetch_add(1, std::memory_order_relaxed);
                            _trigger();   // stays set until the thread's wait takes it: no lock
                        }
                        return;
                    }
#endif
                    std::lock_guard lock(_m);   // the thread reads _next under this lock right before it sleeps
                    _wake.triggers.fetch_add(1, std::memory_order_relaxed);
                    _cv.notify_one();
                    return;
                }
            }
        }

        bool Timers::_start(Timer* armed) {
            RuntimeStart starting;
            if (!starting) {
                return false;
            }
            std::lock_guard lock(_m);
            if (_running && !_stop) {
                return true;   // started by another add meanwhile
            }
            if (timers_held.load(std::memory_order_seq_cst) != 0 && Scheduler::on_worker()) {   // during the join too: a worker still running starts no thread the stop would return with
                timers_resume_hook.store([] { (void)timers_instance()._start(); }, std::memory_order_release);
                timers_deferred.store(true, std::memory_order_seq_cst);   // the workers' next start, or the stop's end with the workers running again, starts the thread (scheduler.h: timers_held)
                if (timers_held.load(std::memory_order_seq_cst) != 0) {   // against the stop's end, which lets go of the hold and then looks at the mark: one of the two sees the other
                    return true;   // a scheduler::stop() in progress: the timer waits in its heap, the add goes on with the thread not started
                }
                // the stop ended meanwhile: started below (or at the end of a join still in progress); the mark stays (cleared here, it was lost when this thread was joined by another stop before a held add pushed its timer), at worst one look at a running thread or one thread started with nothing due
            }
            if (_running) {   // a stop joining the thread (_stop): started again at the end of the join, which takes _m after this (DESIGN 1090)
                _restart = true;
                return true;
            }
            if (!armed) {
                _launch();
                return true;
            }
            return _launch_for(*armed);
        }

        SGCL_NOINLINE bool Timers::_start_keeping() noexcept {
            try {
                return _start();
            } catch (const std::system_error&) {
                return false;   // the process at its limit of threads: the next add starts the thread (its caller gets the error then)
            }
        }

        SGCL_NOINLINE bool Timers::_launch_for(Timer& t) {
            try {
                _launch();
            } catch (const std::system_error&) {
                // Under _m with no thread running: none can pop the timer
                // until the error is out. Still in its heap: cancelled
                // (the flag and its shard's count, as an owner's cancel),
                // so it never fires, and the error reaches the caller.
                // Out of it: a thread started and stopped since the push
                // fired it (or its owner cancelled it and a sweep took
                // it): the arm was served, and the add returns as one
                // whose start succeeded
                Shard& sh = _shards[t.shard];
                std::lock_guard lock(sh.m);
                const uint32_t i = t.place;
                if (i < sh.heap.size && sh.heap.slots[i].get() == &t) {
                    sh.dead.fetch_add(1, std::memory_order_relaxed);
                    t.cancelled.store(true, std::memory_order_release);
                    throw;
                }
            }
            return true;
        }

        void Timers::_launch() {
#if SGCL_TIMERS_KQUEUE
            if (_kq < 0) {
                _open_queue();   // before the thread, kept to the end (a failure: the condition variable)
            }
#endif
            _stop = false;
            if (auto hook = timers_start_test_hook.load(std::memory_order_relaxed); hook && hook()) [[unlikely]] {
                throw_refused_thread();   // a test's refusal: what std::thread throws (thread_memory.h)
            }
            _thread = std::thread([this] { _run(); });   // a throw (the process at its limit of threads) leaves _running and the stop hook as they were: the next add starts the thread again, and stop() finds none to join
            _running = true;
            scheduler_stop_hook.store([] { timers_instance().stop(); }, std::memory_order_release);   // scheduler::stop() stops the timers too
            _started.store(true, std::memory_order_release);
        }

        void Timers::_refused(const Timer& t) {
            if (!t.frame && !t.fire && t.ch && !Scheduler::on_worker()) {
                t.ch->close();
            }
        }

        void Timers::_run() {
            const uintptr_t floor = dead_stack_floor();
            // The thread's wakes (a sleep's task made ready, an after()'s
            // channel closed) are quiet for its whole life (QuietWakes):
            // nobody called it, so a wake whose start of the workers fails
            // (std::system_error: a process at its limit of threads) queues
            // its task for their next start and throws nothing; thrown, it
            // left this function and ended the program (DESIGN 1116)
            QuietWakes quiet;
            std::unique_lock lock(_m);
            for (;;) {
                if (_stop) {
                    return;
                }
                uint64_t epoch = _epoch;
                lock.unlock();
                _next.store(Never, std::memory_order_seq_cst);   // from here an add lowers it, whatever the pass below misses
                auto now = clock::now();
                auto earliest = _pass(now);
                if (auto hook = timers_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook();   // tests/async/timer.cpp: an add between the pass and the sleep
                }
                lock.lock();
                if (_stop) {
                    return;
                }
                auto target = _rep(earliest);
                auto seen = _next.load(std::memory_order_seq_cst);
                while (!_next.compare_exchange_weak(seen, std::min(target, seen), std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                }
                target = std::min(target, seen);   // published: an add later than it leaves the thread asleep, an earlier one waits for this lock to notify
                if ((target <= _rep(now) && target != Never) || _epoch != epoch) {   // a point at max() never fires, not even at the end of time
                    continue;   // due already (an add of a point passed, a tick behind), or the clock moved under the pass
                }
                if (_settled != epoch) {   // nothing due at this time: whoever changed the clock may go on
                    _settled = epoch;
                    _settled_cv.notify_all();
                }
                for (;;) {
                    clear_dead_stack(floor);   // the words the pass's frames left (a timer, what it kept, a frame it woke): scheduler.h
                    _sleep(lock, target, target != Never && !manual_clock_installed.load(std::memory_order_relaxed));   // under a manual clock time moves only by an advance, which wakes the thread
                    if (auto hook = timers_woken_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                        lock.unlock();
                        hook();   // tests/async/timer.cpp: an add while the thread is awake
                        lock.lock();
                    }
                    if (_stop || _epoch != epoch) {
                        break;
                    }
                    // Woken by an add of an earlier point (or by the point,
                    // or spuriously): asleep again towards _next without a
                    // pass while nothing can be due. Every timer in the heaps
                    // is at _next or later: the pass found none earlier than
                    // what it published, and every add since lowered _next to
                    // its point (the adds only lower it until the next raise,
                    // at the top of the loop). So with _next after now nothing
                    // is due, and the pass, which takes every shard's lock
                    // that the adds take, is not made (DESIGN 1046). A point
                    // within NearPoint of now takes the pass as before: the
                    // pass's own time often brings it due, where a sleep
                    // towards it costs a wait in the kernel more (bench_async
                    // sleep, a sleep of a microsecond after another, the
                    // median of 12 runs at four placements: 5.6, 7.2, 4.6 and
                    // 5.8 us with it, as before this change; 5.9, 7.8, 5.6
                    // and 5.5 us without it). This read only chooses the
                    // point the thread sleeps towards; whether it sleeps is
                    // decided by _sleep's guard, on the kqueue the store of
                    // _wake.asleep and the look at _next after it (an add
                    // that lowers _next after this read is seen there, or
                    // sees the flag and triggers), on the condition variable
                    // _m, held from here into the wait, which an add takes
                    // to notify
                    const auto n = _next.load(std::memory_order_seq_cst);
                    if (n != Never && n <= _rep(clock::now() + NearPoint)) {
                        break;   // due or near: a pass
                    }
                    target = n;
                }
            }
        }

        void Timers::_sleep(std::unique_lock<std::mutex>& lock, time_point::rep target, bool timed) {
#if SGCL_TIMERS_KQUEUE
            if (_kq >= 0) {
                // asleep, then a look at _next: an add that lowered it
                // after the thread published `target` either is seen
                // here or sees `_wake.asleep` and triggers (_lower); an add
                // while the thread is awake makes no call
                _wake.asleep.store(true, std::memory_order_seq_cst);
                _thread_counts.sleeps.fetch_add(1, std::memory_order_relaxed);
                if (_next.load(std::memory_order_seq_cst) < target) {
                    _wake.asleep.store(false, std::memory_order_relaxed);
                    return;
                }
                lock.unlock();   // a notify meanwhile leaves the user event set: the wait returns at once
                struct kevent change;
                int changes = 0;
                if (timed) {
                    const auto rel = std::chrono::duration_cast<std::chrono::nanoseconds>(time_point::duration(target) - clock::now().time_since_epoch()).count();
                    EV_SET(&change, TimerIdent, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, rel > 0 ? rel : 0, nullptr);   // armed again over a timer not yet fired
                    changes = 1;
                }
                struct kevent events[2];
                int got = 0;
                sgcl::detail::parked([&] { got = ::kevent(_kq, &change, changes, events, 2, nullptr); });   // an interruption is a spurious wake
                _wake.asleep.store(false, std::memory_order_relaxed);   // a trigger seen stale is one spurious wake
                _thread_counts.waits.fetch_add(1, std::memory_order_relaxed);
                for (int i = 0; i < got; ++i) {
                    (events[i].ident == WakeIdent ? _thread_counts.by_notify : _thread_counts.by_point).fetch_add(1, std::memory_order_relaxed);
                }
                lock.lock();
                return;
            }
#endif
            _thread_counts.sleeps.fetch_add(1, std::memory_order_relaxed);
            _thread_counts.waits.fetch_add(1, std::memory_order_relaxed);
            bool timeout = false;
            if (!timed) {
                sgcl::detail::parked([&] { _cv.wait(lock); });
            } else {
                sgcl::detail::parked([&] { timeout = _cv.wait_until(lock, time_point(time_point::duration(target))) == std::cv_status::timeout; });
            }
            (timeout ? _thread_counts.by_point : _thread_counts.by_notify).fetch_add(1, std::memory_order_relaxed);   // a spurious wake counts as a notify
        }

        void Timers::_notify() noexcept {
#if SGCL_TIMERS_KQUEUE
            if (_kq >= 0) {
                _trigger();
                return;
            }
#endif
            _cv.notify_one();
        }

#if (SGCL_TIMERS_KQUEUE)
        void Timers::_open_queue() noexcept {
            int kq = ::kqueue();
            if (kq < 0) {
                return;
            }
            struct kevent ev;
            EV_SET(&ev, WakeIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
            if (::kevent(kq, &ev, 1, nullptr, 0, nullptr) < 0) {
                ::close(kq);
                return;
            }
            _kq = kq;
        }
#endif

        void add_timer(time_point when, duration period, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
            root_ptr<Timer> t = make_tracked<Timer>();
            t->when = when;
            t->period = period;
            t->keep = keep;
            t->ch = ch;
            timers_instance().add(std::move(t));
        }

        tracked_ptr<Timer> add_timer(time_point when, const tracked_ptr<void>& keep, void (*fire)(void*)) {
            root_ptr<Timer> t = make_tracked<Timer>();
            t->when = when;
            t->keep = keep;
            t->fire = fire;
            tracked_ptr<Timer> handle(t);   // for the owner that may cancel it
            timers_instance().add(std::move(t));
            return handle;
        }

        void wait_for_idle_workers() noexcept {
            for (;;) {
                auto st = scheduler::get_statistics();
                if (st.workers == 0 || (st.global_queued == 0 && st.local_queued == 0 && st.spinning == 0 && st.sleeping == st.workers)) {
                    return;
                }
                std::this_thread::yield();
            }
        }
    }

    void manual_clock::advance_to(time_point t) noexcept {
        assert(!detail::on_worker() && "advance() blocks the worker, which it waits for: move the clock from a thread that is no worker");
        assert(_installed);
        assert(t >= now());
        detail::wait_for_idle_workers();   // the tasks already running reach their waits: their timers are armed
        detail::manual_clock_now.store(t.time_since_epoch().count(), std::memory_order_release);
        detail::timers_instance().clock_changed();
        detail::wait_for_idle_workers();   // the tasks woken reach theirs
    }

    void manual_clock::run(task<> t) {
        assert(!detail::on_worker() && "run(t) blocks the worker: co_await t from a task");
        _drive(t);
        t.wait();
    }
}
