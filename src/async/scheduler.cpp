//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/scheduler.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/scheduler.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/coroutine.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/env.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/ticks.h>
#include <sgcl/core/unique_ptr.h>
#include <src/core/detail/library_settings.h>   // SGCL_WORKER_STACK_CLEAR, SGCL_WORKER_SPIN_US
#include <src/async/scheduler_hooks.h>
#include <src/async/thread_memory.h>
#include <sgcl/core/detail/park.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace sgcl::inline v1::async {
    namespace detail {
#if (SGCL_REACTOR_IN_WORKERS)
        constinit PollSeat poll_seat;
#endif

        constinit std::atomic<unsigned> worker_spin_us = {sgcl::detail::settings::worker_spin_microseconds};

        constinit std::atomic<bool> worker_spin_set = {false};

        static constinit std::atomic<bool> worker_spin_env_read = {false};

        void resolve_worker_spin() noexcept {
            if (worker_spin_env_read.load(std::memory_order_acquire) || worker_spin_env_read.exchange(true, std::memory_order_acq_rel)) {
                return;
            }
            const unsigned spin = env_unsigned("SGCL_WORKER_SPIN_US", config::worker_spin_microseconds);
            if (!worker_spin_set.load(std::memory_order_relaxed)) {
                worker_spin_us.store(spin, std::memory_order_relaxed);
            }
        }

        auto ExecutorQueue::_pop_wait() noexcept -> Frame {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                sim::detail::blocking_wait("an executor's run() waits on the run's thread");
            }
#endif
            const uint64_t until = spin_until();
            detail::Backoff<32> backoff;
            do {
                if (auto f = take()) {
                    return f;
                }
                if (stopping.load(std::memory_order_acquire)) {
                    return Frame();
                }
                backoff();
            } while (cpu_ticks() < until);
            for (;;) {
                if (auto f = take()) {
                    return f;
                }
                if (stopping.load(std::memory_order_acquire)) {
                    return Frame();
                }
                _park();
            }
        }

        void ExecutorQueue::_park() noexcept {
            _parked.store(1, std::memory_order_seq_cst);
            if (!_empty()) {
                _parked.store(0, std::memory_order_relaxed);
                std::this_thread::yield();
                return;
            }
            if (!stopping.load(std::memory_order_seq_cst)) {
                sgcl::detail::parked([&] { _parked.wait(1, std::memory_order_seq_cst); });
            }
            _parked.store(0, std::memory_order_relaxed);
        }

        constinit std::atomic<void (*)(unsigned)> worker_idle_hook = {nullptr};

        constinit std::atomic<bool (*)(unsigned) noexcept> scheduler_start_test_hook = {nullptr};

        constinit std::atomic<void (*)() noexcept> scheduler_room_test_hook = {nullptr};

        constinit std::atomic<void (*)() noexcept> scheduler_refused_test_hook = {nullptr};

        constinit std::atomic<void (*)()> scheduler_steal_test_hook = {nullptr};

        namespace {
            // A queue or a ring of a start, made before the lock (Scheduler::_start): the tests' hook first
            template<class X>
            SGCL_NOINLINE unique_ptr<X> make_before_lock() {
                if (auto hook = scheduler_room_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook();
                }
                return make_tracked<X>();
            }
        }

        constinit std::atomic<unsigned> timers_held = {0};

        constinit std::atomic<bool> timers_deferred = {false};

        constinit std::atomic<void (*)()> timers_resume_hook = {nullptr};

        constinit thread_local unsigned quiet_wakes = 0;

        constinit std::atomic<uint32_t> runtime_state = {0};

        void Scheduler::dump(FILE* out) noexcept {
            std::fprintf(out, "spinning %u sleepers %llx global empty %d stop %d\n", _spinning.load(), (unsigned long long)_sleepers.load(), (int)_global->ready.empty(), (int)_stop.load());
#if SGCL_REACTOR_IN_WORKERS
            std::fprintf(out, "  seat %x enabled %d inside %u\n", poll_seat.holder.load(), (int)poll_seat.enabled.load(), poll_seat.inside.load());
#endif
            for (unsigned i = 0; i < _locals.size(); ++i) {
                auto& l = *_locals[i];
                std::fprintf(out, "  w%u h %u t %u next %p park %u in_queue %d\n", i, l.head.load(), l.tail.load(), (void*)l.next.get(), l.park.load(), (int)l.in_queue.load());
            }
        }

        SGCL_NOINLINE bool Scheduler::_start_for(Frame* frames, unsigned n, bool quiet) {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::take_frames(frames, n)) [[unlikely]] {
                return false;   // the world's (src/sim/world.cpp): the workers stay stopped for the run
            }
#endif
            try {
                bool started = _start();
                if (started) {
                    _resume_timers();
                }
                return started;
            } catch (const std::system_error&) {
                {
                    unique_ptr<Global> made;   // made before the lock (RULES 3.8, DESIGN 686), destroyed after it when another start published one first
                    std::unique_lock lock(_lifecycle);
                    while (!_global && !made) {
                        lock.unlock();
                        made = make_before_lock<Global>();
                        lock.lock();
                    }
                    _make_queues(made);
                }
                if (auto hook = scheduler_refused_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook();   // tests/async/reactor.cpp: another thread's start ends here first
                }
                if (n == 1) {
                    _global->ready.push(std::move(frames[0]));
                } else {
                    _global->ready.push_range(frames, frames + n);
                }
                // Another thread's start may have ended between this one's
                // failure and the push: its workers, finding the queue empty,
                // may be asleep, and the frames would wait for an unrelated
                // wake. The push, a seq_cst fence, then the look at _running:
                // running, one sleeper is woken as any enqueue's push wakes
                // one; not running yet, the start's store of _running comes
                // after this fence, and its workers' fences after that, so
                // their look at the queue before they sleep finds the frames
                // (pitfall 23; DESIGN 1116). Outside _lifecycle: the push
                // allocates a node, which no hold of that lock may do (RULES
                // 3.8, DESIGN 686)
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (_running.load(std::memory_order_relaxed)) {
                    _wake_one_if_none_looking();
                }
                if (!quiet && quiet_wakes == 0) {
                    throw;
                }
                return false;
            }
        }

        SGCL_NOINLINE bool Scheduler::_through_gate() noexcept {
            int gate;
            while ((gate = _gate.load(std::memory_order_acquire)) == GateClosed) {
                sgcl::detail::parked([&] { _gate.wait(GateClosed, std::memory_order_acquire); });
            }
            return gate == GateOpen;
        }

#if (SGCL_REACTOR_IN_WORKERS)
        bool Scheduler::_place_dispatched(Frame& frame) {
            const auto last = frame_live_word(frame.get()).load(std::memory_order_relaxed) >> 1;   // above the core's bit (scheduler.h: _resume)
            Local* self = _dispatch_self;
            Local* owner = last && last <= pool() ? _locals[last - 1].get() : nullptr;
            if (owner && owner != self && _hand_to(*owner, frame)) {
                return true;
            }
            if (auto keep = _dispatch_keep; keep && !*keep) {
                *keep = std::move(frame);
                return true;
            }
            if (owner && owner == self && !self->next) {
                self->next = std::move(frame);   // run after the one kept, on this worker (the owner's own slot: _local is cleared, not changed)
                return true;
            }
            return false;
        }
#endif

        // The inbox's lock tried once, never waited for (DESIGN 1430): held,
        // it is another thread's hand-over filling the inbox, or the owner
        // taking what it holds (between its looks or as it stops looking);
        // either way the task goes to the next looker or the
        // global queue as when no looker is free. A wait here let any
        // number of threads outside the pool spin on one worker's word for
        // a hand-over that is only ever a shortcut: with 48 at it, the
        // holder's release under the thread sanitizer waited behind their
        // exchanges for minutes, every other worker asleep. The look at the
        // word before the exchange keeps a held lock's line shared
        bool Scheduler::_hand_to(Local& l, Frame& frame, bool quiet) noexcept {
            if (!l.looking.load(std::memory_order_relaxed)) {
                return false;
            }
            if (l.inbox_lock.load(std::memory_order_relaxed) || l.inbox_lock.exchange(1, std::memory_order_acquire)) {
                return false;
            }
            const bool ok = l.looking.load(std::memory_order_relaxed) && !l.inbox;
            if (ok) {
                l.inbox = std::move(frame);
                l.inbox_quiet = quiet;
                l.has_inbox.store(true, std::memory_order_release);
            }
            _inbox_unlock(l);
            return ok;
        }

        bool Scheduler::_hand_to_looker(Frame& frame) noexcept {
            const auto last = frame_live_word(frame.get()).load(std::memory_order_relaxed) >> 1;   // above the core's bit (scheduler.h: _resume)
            const unsigned n = pool();
            if (last && last <= n && _hand_to(*_locals[last - 1], frame, true)) {
                return true;
            }
            // another looker: the workers awake (not among the sleepers),
            // a look at the flag of a few of them; nothing written on the
            // way of a look for this (a set of the lookers kept by the
            // looks themselves cost 5 to 10 per cent of CPU to a broadcast
            // from a thread, measured)
            const uint64_t active = n >= MaxWorkers ? ~uint64_t(0) : (uint64_t(1) << n) - 1;
            uint64_t set = active & ~_sleepers.load(std::memory_order_relaxed);
            if (last && last <= MaxWorkers) {
                set &= ~(uint64_t(1) << (last - 1));
            }
            for (unsigned probes = 0; set && probes < LookerProbes; ++probes) {
                const auto i = (unsigned)std::countr_zero(set);
                set &= set - 1;
                if (_hand_to(*_locals[i], frame, true)) {
                    return true;
                }
            }
            return false;
        }

        SGCL_NOINLINE void Scheduler::_take_credit(Local& local) noexcept {
            for (unsigned round = 0; local.park.load(std::memory_order_acquire) == 0; ++round) {
                if (round < CreditSpins) {
                    os::spin_pause();
                } else {
                    std::this_thread::yield();
                }
            }
            local.park.store(0, std::memory_order_relaxed);
        }

        constinit thread_local Scheduler::Local* Scheduler::_local = nullptr;

        constinit thread_local unsigned Scheduler::_index = 0;

        constinit thread_local bool Scheduler::_dispatching = false;

        constinit thread_local Scheduler::Local* Scheduler::_dispatch_self = nullptr;

        constinit thread_local Scheduler::Frame* Scheduler::_dispatch_keep = nullptr;

        constinit std::atomic<Scheduler*> scheduler_singleton{nullptr};

        Scheduler& make_scheduler_instance() noexcept {
            struct Instance : Scheduler {
                ~Instance() {
                    runtime_exit();
                }
            };
            static Instance scheduler;
            scheduler_singleton.store(&scheduler, std::memory_order_release);
            return scheduler;
        }

        SGCL_NOINLINE void clear_dead_stack(uintptr_t floor) noexcept {
            uintptr_t here = (uintptr_t)&here;
            constexpr size_t clear = sgcl::detail::settings::worker_stack_clear;
            uintptr_t limit = here > clear ? here - clear : 0;
            if (limit < floor) {
                limit = floor;
            }
            detail::os::hidden_call([](void*) {}, nullptr, limit);
        }

        SGCL_INLINE_HOT uintptr_t Scheduler::_dead_stack_limit(const Local& local, uintptr_t here) noexcept {
            constexpr size_t clear = sgcl::detail::settings::worker_stack_clear;
            uintptr_t limit = here > clear ? here - clear : 0;
            return limit < local.stack_floor ? local.stack_floor : limit;
        }

        WakeBatch::~WakeBatch() {
            if (_n) {
                try {
                    _flush();
                } catch (...) {
                }
            }
        }

        void WakeBatch::_keep_error() noexcept {
            if (!_error) {
                _error.emplace(std::current_exception());
            }
        }

        void WakeBatch::_flush_full() noexcept {
            try {
                _flush();
            } catch (...) {   // the frames queued for the next start: the walk goes on, flush() throws
                _keep_error();
            }
        }

        void WakeBatch::_finish() {
            if (_n) {
                try {
                    _flush();
                } catch (...) {
                    _keep_error();
                }
            }
            if (_error) {
                std::exception_ptr error = std::move(*_error);
                _error.reset();
                std::rethrow_exception(std::move(error));
            }
        }

        constinit std::atomic<void (*)()> scheduler_stop_hook = {nullptr};

        constinit std::atomic<void (*)()> scheduler_stop_hook2 = {nullptr};

        constinit std::atomic<void (*)()> scheduler_stop_hook3 = {nullptr};

        constinit std::atomic<void (*)()> reactor_exit_hook = {nullptr};

        void runtime_exit() {
            if (runtime_state.fetch_or(RuntimeExiting, std::memory_order_seq_cst) & RuntimeExiting) {
                return;
            }
            while (runtime_state.load(std::memory_order_acquire) >= RuntimeStartUnit) {
                std::this_thread::yield();   // a start in progress: a thread made, a lock held for a moment
            }
            if (auto hook = scheduler_stop_hook3.load(std::memory_order_acquire)) {
                hook();
            }
            scheduler_instance().stop();
            if (auto hook = scheduler_stop_hook.load(std::memory_order_acquire)) {
                hook();
            }
            if (auto hook = reactor_exit_hook.load(std::memory_order_acquire)) {
                hook();
            }
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void Scheduler::stop() {
            assert(!on_worker() && "scheduler::stop() from a task would join the calling thread");
            std::lock_guard lock(_lifecycle);
            if (_workers.empty()) {
                return;
            }
            _stop.store(true, std::memory_order_release);
            _wake_all();
            for (auto& w : _workers) {
                w.join();
            }
            _workers.clear();
            _running.store(false, std::memory_order_release);
            // the queues stay: a frame made ready from another thread
            // while the workers are being joined (a promise set from a
            // callback, a send from a plain thread) is pushed on them,
            // not on a freed queue, and runs at the next start, as the
            // page says; the counters start afresh with the workers
        }

        auto Scheduler::statistics() -> Statistics {
            Statistics st;
            if (runtime_exiting()) {
                return st;   // the workers joined, the mutex perhaps destroyed (runtime_exit)
            }
            std::lock_guard lock(_lifecycle);
            if (!_running.load(std::memory_order_acquire)) {
                return st;
            }
            st.workers = (unsigned)_workers.size();
            st.global_queued = _global->ready.size();
            for (auto& l : _locals) {
                st.local_queued += l->tail.load(std::memory_order_acquire) - l->head.load(std::memory_order_acquire) + (l->next ? 1 : 0);
            }
            st.spinning = _spinning.load(std::memory_order_acquire);
            st.sleeping = (unsigned)std::popcount(_sleepers.load(std::memory_order_acquire));
            return st;
        }

        unsigned Scheduler::workers() {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                return sim::detail::workers();   // options::workers: one thread runs everything
            }
#endif
            if (!_running.load(std::memory_order_acquire)) [[unlikely]] {
                if (!_start()) {
                    return 0;   // the program is ending: none started
                }
                _resume_timers();
            }
            return (unsigned)_workers.size();
        }

        void Scheduler::set_workers(unsigned n) {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                sim::detail::escape("scheduler::set_workers during a run");
                return;
            }
#endif
            assert(!on_worker() && "scheduler::set_workers() from a task would join the calling thread");
            if (runtime_exiting()) {
                return;
            }
            {
                std::lock_guard lock(_lifecycle);
                _workers_set = true;
                _workers_asked = n;
                if (!_running.load(std::memory_order_acquire) || _resolve_workers() == _workers.size()) {
                    return;
                }
            }
            stop();
            if (_start()) {
                _resume_timers();
            }
        }

        void Scheduler::_enqueue_batch(Frame* frames, unsigned n) {
            if (!_running.load(std::memory_order_acquire)) [[unlikely]] {
                if (!_start_for(frames, n, false)) {
                    return;
                }
            }
            if (auto local = _local) {
                auto t = local->tail.load(std::memory_order_relaxed);
                auto h = local->head.load(std::memory_order_acquire);
                auto k = std::min<uint32_t>(n, Local::Size - (t - h));
                _clear_before_push(*local, h, t + k);
                for (uint32_t i = 0; i < k; ++i) {
                    sgcl::atomic_ref<Frame>(local->slots[(t + i) % Local::Size]).store(frames[i], std::memory_order_release);
                }
                if (k) {
                    local->tail.store(t + k, std::memory_order_release);
                }
                for (uint32_t i = k; i < n; ++i) {
                    _global->ready.push(std::move(frames[i]));
                }
            } else {
                _global->ready.push_range(frames, frames + n);
            }
            _wake_one_if_none_looking();
        }

        unsigned Scheduler::_resolve_workers() noexcept {
            if (!_env_read) {
                _env_read = true;
                _workers_env = env_unsigned("SGCL_WORKERS", config::workers);
                resolve_worker_spin();
            }
            const unsigned asked = _workers_set ? _workers_asked : _workers_env;
            return std::min(MaxWorkers, asked ? asked : std::max(1u, std::thread::hardware_concurrency()));
        }

        void Scheduler::_resume_timers() noexcept {
            if (timers_deferred.load(std::memory_order_seq_cst) && timers_deferred.exchange(false, std::memory_order_seq_cst)) [[unlikely]] {
                if (auto hook = timers_resume_hook.load(std::memory_order_acquire)) {
                    try {
                        hook();
                    } catch (...) {
                        timers_deferred.store(true, std::memory_order_release);
                    }
                }
            }
        }

        bool Scheduler::_start() {
            RuntimeStart starting;
            if (!starting) {
                return false;
            }
            // The queues and the rings a start needs are made before the
            // lock (RULES 3.8, DESIGN 686): a destructor in a sweep that
            // wakes a task while the workers are stopped starts them, and
            // takes this lock; an allocation under it at the memory
            // ceiling waits for that sweep. The hold that finds something
            // missing lets go, it is made, and the hold looks again; what
            // another start published meanwhile leaves the made ones
            // spare, destroyed after the lock
            unique_ptr<Global> global;
            std::vector<unique_ptr<Local>> rings;
            std::unique_lock lock(_lifecycle);
            unsigned n;
            for (;;) {
                if (_running.load(std::memory_order_acquire)) {
                    return true;
                }
                n = _resolve_workers();
                const bool queues = _global || global;
                size_t have = _locals.size() + rings.size();
                if (queues && have >= n) {
                    break;
                }
                lock.unlock();
                if (!queues) {
                    global = make_before_lock<Global>();
                }
                for (; have < n; ++have) {
                    auto ring = make_before_lock<Local>();
                    try {
                        rings.push_back(std::move(ring));
                    } catch (const std::bad_alloc&) {   // plain memory refused: as managed memory's, the end (RULES §5; DESIGN 1145)
                        sgcl::detail::os::memory_refused("the scheduler's list of rings");
                    }
                }
                lock.lock();
            }
            os::raise_open_files();   // once per process: the soft limit of descriptors to the hard one (resource_limit.h)
            _sleepers.store(0, std::memory_order_relaxed);
            _spinning.store(0, std::memory_order_relaxed);
            _make_queues(global);
            for (auto& l : _locals) {
                l->park.store(0, std::memory_order_relaxed);   // the wake of the stop, taken by nobody: a worker starting with it would count itself woken and leave its bit among the sleepers
            }
            while (_locals.size() < n) {
                _locals.push_back(std::move(rings.back()));   // the room reserved with the queues: no allocation
                rings.pop_back();
            }
            // fewer workers than rings (set_workers): what the rings
            // past n hold, and their next slots, go to the global
            // queue, which the workers take from; nobody runs them
            // meanwhile (the workers are joined)
            for (size_t i = n; i < _locals.size(); ++i) {
                Local& l = *_locals[i];
                if (l.next) {
                    _global->ready.push(l.next);
                    l.next = nullptr;
                }
                auto h = l.head.load(std::memory_order_relaxed);
                auto t = l.tail.load(std::memory_order_relaxed);
                for (; h != t; ++h) {
                    _global->ready.push(l.slots[h % Local::Size]);
                }
                l.head.store(t, std::memory_order_relaxed);
                _clear_taken(l, t);
            }
            _active = n;
            _pool.store(n, std::memory_order_relaxed);
            _stop.store(false, std::memory_order_release);
            _gate.store(GateClosed, std::memory_order_relaxed);
            try {
                _workers.reserve(n);
            } catch (const std::bad_alloc&) {
                sgcl::detail::os::memory_refused("the scheduler's list of workers");
            }
            try {
                for (unsigned i = 0; i < n; ++i) {
                    if (auto hook = scheduler_start_test_hook.load(std::memory_order_relaxed); hook && hook(i)) [[unlikely]] {
                        throw_refused_thread();   // a test's refusal: what std::thread throws (thread_memory.h)
                    }
                    _workers.emplace_back([this, i] {
                        if (_through_gate()) {
                            _run(i);
                        }
                    });
                }
            } catch (...) {
                _gate.store(GateAborted, std::memory_order_release);
                _gate.notify_all();
                for (auto& w : _workers) {
                    w.join();
                }
                _workers.clear();
                refused_thread_memory("a worker's thread");   // std::bad_alloc ends here (thread_memory.h), a refused thread goes on to _start_for
                throw;
            }
            _running.store(true, std::memory_order_seq_cst);   // seq_cst: against the end of a scheduler::stop() (resume_timers_if_running)
            _gate.store(GateOpen, std::memory_order_release);
            _gate.notify_all();
            return true;
        }

        void Scheduler::_run(unsigned index) {
            _local = _locals[index].get();
            _index = index;
            detail::thread_place = int(index);   // on_unhandled's default names the worker (coroutine.h)
            Local& local = *_local;
            local.stack_floor = detail::current_thread().stack_begin() + config::stack_guard_margin;
            uint32_t tick = 0;
            local.chain = 0;            // frames run from `next` and transfers in a row (_transfer_from)
            local.mark = index + 1;     // this worker in the header of every frame it runs (_resume, _transfer_to)
#if SGCL_REACTOR_IN_WORKERS
            bool look_again = false;   // the limit of the lookers (_may_look) passed over once, after a sleep
#endif
            for (;;) {
                if (local.next) {
                    // A chain of hand-overs (a ping-pong over a channel,
                    // a loop of co_await) would hold this worker for as
                    // long as it goes on, and the frames of its ring and
                    // the global queue would wait for its end: with one
                    // worker, forever. Every NextChain-th the frame goes
                    // to the end of the ring instead, behind the others.
                    // A transfer (a task started by its co_await, a task's
                    // end to its awaiter) counts in the same chain, and is
                    // refused at its limit (_transfer_from): its frame then
                    // comes here, and goes to the ring. A transfer refused
                    // at the worker's depth (TransferDepth) comes here too,
                    // and runs from this frame as any run of next does
                    if (++local.chain < NextChain || _chain_goes_on(local)) {
                        Frame f = local.next;   // a move of a tracked_ptr is a copy: taken, then cleared
                        local.next = nullptr;
                        _resume(local, f);
                        continue;
                    }
                    _push_local(local, local.next);
                    local.next = nullptr;
                }
                local.chain = 0;
                // the global queue every so often, so that its tasks are
                // not starved by a busy ring
                if (++tick % 61 == 0) {
                    if (auto f = _global->ready.try_pop()) {
                        _resume(local, *f);
                        continue;
                    }
                }
                if (auto f = _pop_local(local)) {
                    _resume(local, f);
                    continue;
                }
#if SGCL_REACTOR_IN_WORKERS
                // The run of the task the last look's own poll gave this
                // worker (_find_work: polled_at), from that look's end to
                // here, out of work again: longer than LateUs (half a
                // millisecond, half the reactor's period), the worker was
                // away (taken off its core, or in a long task), and the looks'
                // polled tasks wake a sleeper for WakeWindowUs (_find_work;
                // DESIGN 884 point 5). Here, before the look, its refusal
                // (_may_look, another worker looking) and the sleep: a
                // refused look leaves no stale stamp for the look after the
                // sleep. A run of a hop of an exchange over a connection is a
                // few microseconds; one counter read a run
                if (local.polled_at != 0) {
                    const uint64_t now = cpu_ticks();
                    if (now - local.polled_at > ticks_of_microseconds(PollSeat::LateUs)) {
                        poll_seat.away_at.store(now, std::memory_order_relaxed);
                    }
                    local.polled_at = 0;
                }
                if (look_again || _may_look()) {
                    look_again = false;
                    if (auto f = _find_work(local)) {
                        _resume(local, f);
                        continue;
                    }
                } else {
                    // refused a look: the ring's slots taken nulled, as
                    // the look does first (_find_work), or the sleeper
                    // keeps those tasks' frames alive; the dead stack is
                    // cleared at the sleep below
                    _clear_taken(local, local.head.load(std::memory_order_acquire));
                }
#else
                if (auto f = _find_work(local)) {
                    _resume(local, f);
                    continue;
                }
#endif
                if (_stop.load(std::memory_order_acquire)) {
#if SGCL_REACTOR_IN_WORKERS
                    if (_unseat()) {
                        poll_seat.wake_backstop();   // nobody else to read the reactor's queue
                    }
#endif
                    return;
                }
                if (auto hook = worker_idle_hook.load(std::memory_order_relaxed)) {
                    hook(index);   // slog's buffered lines of this worker, written before it sleeps
                }
                Frame found;   // a task the reactor's queue made ready, taken in the sleep
#if SGCL_REACTOR_IN_WORKERS
                look_again = true;   // back from the sleep (work seen, a task run): the next look is not refused
#endif
                // The sleep in the kernel with the dead stack below this
                // loop zeroed first and this loop's registers hidden for
                // its length (os::hidden_call), DESIGN 563: the look's
                // clear (_find_work) comes before its spin, and the spin,
                // the hook above and the last task's frames left words
                // just below here, where the sleep's own frame lies next
                // (a connection of HTTP/2 was held through a whole idle
                // worker by such a word). Once per sleep, never per task
                SleepCall call{this, &local, &found, Woken::none};
                detail::os::hidden_call([](void* p) noexcept {
                    auto& c = *static_cast<SleepCall*>(p);
                    c.woken = c.self->_sleep(*c.local, *c.found);
                }, &call, _dead_stack_limit(local, (uintptr_t)&call));
                switch (call.woken) {
                case Woken::credited:
                    // woken with the credit of a looking worker: this
                    // one is looking now, and the credit is its own
                    if (found) {
                        _leave_with_work();
                        _resume(local, found);
                    } else if (auto f = _find_work(local, true)) {
                        _resume(local, f);
                    }
                    break;
                case Woken::look:
                    // the seat at the reactor's queue is this worker's,
                    // and work came as it was going to sleep: a look
                    // (which keeps the seat while it finds nothing)
                    if (auto f = _find_work(local)) {
                        _resume(local, f);
                    }
                    break;
                case Woken::none:
                    if (found) {
                        _resume(local, found);
                    }
                    break;
                }
            }
        }

        bool Scheduler::_chain_goes_on(Local& l) noexcept {
            if (l.tail.load(std::memory_order_relaxed) != l.head.load(std::memory_order_acquire) || !scheduler_instance()._global->ready.empty()) {
                return false;   // a frame waits: the ring gets its turn (_run)
            }
            l.chain = 0;
            return true;
        }

        std::coroutine_handle<> Scheduler::_go_on(std::coroutine_handle<> h, const Frame& frame) noexcept {
            Local* l = _local;
            if (l && l->top == (uintptr_t)frame.get() && l->depth < TransferDepth) {
                ++l->depth;   // h is the frame the loop runs (the top stays), so only the depth
                return h;
            }
            // rules-lint: ok E4, E7: the quiet form: enqueue<true> hands _start_for quiet = true, which returns false where it would rethrow the refused start, and puts the executor's push in a QuietWakes scope (the walks of E4 and E7 are not path-sensitive; E4 since the starts throw a typed refusal, DESIGN 1500)
            scheduler_instance().enqueue<true>(frame, true);   // as final_awaiter's end makes an awaiter ready: noexcept, queued for the next start where the workers cannot start
            return std::noop_coroutine();
        }

        void Scheduler::_push_global(Frame frame) noexcept {
            _global->ready.push(std::move(frame));
        }

        void Scheduler::_leave_with_work() noexcept {
            const auto looking = _spinning.fetch_sub(1, std::memory_order_acq_rel);
#if SGCL_REACTOR_IN_WORKERS
            const bool unseated = _unseat();
#else
            const bool unseated = false;
#endif
            if (looking == 1 || unseated) {
                _keep_looking();
            }
        }

        auto Scheduler::_take_own(Local& local) noexcept -> Frame {
            if (local.next) {
                Frame f = local.next;
                local.next = nullptr;
                return f;
            }
            return _pop_local(local);
        }

#if (SGCL_REACTOR_IN_WORKERS)
        auto Scheduler::_poll(Local& mine) -> Frame {
            alignas(16) unsigned char events[PollSeat::BufferBytes];
            Frame first;
            int n = poll_seat.wait(events, PollSeat::Capacity, false);
            if (n > 0) {
                poll_seat.dispatch(events, n, first);
                if (!first) {
                    first = _take_own(mine);
                }
            } else if (n < 0 && _unseat()) {
                poll_seat.wake_backstop();   // the queue closed or failed: the reactor's thread sees to it
            }
            return first;
        }
#endif

        auto Scheduler::_inbox_take(Local& l, bool& quiet) noexcept -> Frame {
            _inbox_lock(l);
            Frame f = l.inbox;
            if (f) {
                quiet = l.inbox_quiet;
                l.inbox = nullptr;
                l.has_inbox.store(false, std::memory_order_relaxed);
            }
            _inbox_unlock(l);
            return f;
        }

        auto Scheduler::_inbox_leave(Local& l, bool& quiet) noexcept -> Frame {
            _inbox_lock(l);
            l.looking.store(false, std::memory_order_relaxed);
            Frame f = l.inbox;
            if (f) {
                quiet = l.inbox_quiet;
                l.inbox = nullptr;
                l.has_inbox.store(false, std::memory_order_relaxed);
            }
            _inbox_unlock(l);
            return f;
        }

        void Scheduler::_inbox_lock(Local& l) noexcept {
            Backoff<16> backoff;
            while (l.inbox_lock.exchange(1, std::memory_order_acquire)) {
                backoff();
            }
        }

        auto Scheduler::_pop_local(Local& local) noexcept -> Frame {
            for (;;) {
                auto h = local.head.load(std::memory_order_acquire);
                auto t = local.tail.load(std::memory_order_relaxed);
                if (h == t) {
                    return Frame();
                }
                // rules-lint: ok the owner's own ring: only its thread writes its slots, and only it pops (T3)
                Frame f = local.slots[h % Local::Size];
                if (local.head.compare_exchange_strong(h, h + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    if (h + 1 - local.cleared >= Local::ClearBatch) {
                        _clear_taken(local, h + 1);
                    }
                    return f;
                }
            }
        }

        void Scheduler::_clear_taken(Local& local, uint32_t head) noexcept {
            for (uint32_t i = local.cleared; i != head; ++i) {
                sgcl::atomic_ref<Frame>(local.slots[i % Local::Size]).store(nullptr, std::memory_order_relaxed);
            }
            local.cleared = head;
        }

        // Every slot of the victim read through atomic_ref's load (DESIGN
        // 1132): the word read, published in this thread's hazard pointer,
        // read again until the two agree, the frame then held by the
        // tracked_ptr the load builds, whose barrier runs under the hazard
        // (atomic_word.h: _load; DESIGN 586). A thief's head may be stale:
        // the owner and other thieves have taken the slots since, and three
        // writers may have written a slot meanwhile: the owner nulling the
        // slots taken (_clear_taken, DESIGN 254), the owner's pushes a lap
        // later (_push_local, _enqueue_batch), and, past the victim's tail,
        // the victim as a thief itself (its copies into its ring and its
        // nulls after a failed exchange, below). Of their stores the
        // owner's null and the victim's null of its copies drop the frame
        // the slot held; the pushes and the copies overwrite a null
        // (_clear_before_push; a thief's ring cleared to its head), a push
        // a lap later giving the stale thief another, live frame to read,
        // whose last reference the owner's later null may drop. The word
        // read may so be the last reference to a frame whose task has
        // ended. Read plainly and copied, the frame was the thief's register
        // alone between the read and the copy's barrier, which no scan sees,
        // and a cycle completed in between freed it (the barrier then wrote
        // a state into a free slot). Under the hazard the collector sees the
        // address until the copy holds it. A slot read null was taken (the
        // owner nulls only below the head), so the exchange would fail:
        // the copies stop there and the steal starts again.
        auto Scheduler::_steal(Local& victim, Local& mine) noexcept -> Frame {
            for (;;) {
                auto h = victim.head.load(std::memory_order_acquire);
                auto t = victim.tail.load(std::memory_order_acquire);
                auto n = t - h;
                n = n - n / 2;
                if (n == 0 || n > Local::Size) {
                    return Frame();
                }
                auto mt = mine.tail.load(std::memory_order_relaxed);
                auto room = Local::Size - (mt - mine.head.load(std::memory_order_acquire));
                if (n - 1 > room) {
                    n = room + 1;
                }
                assert(mine.cleared == mine.head.load(std::memory_order_relaxed) && "a thief's ring is empty and cleared (_find_work): no slot it fills is nulled later");
                Frame first = sgcl::atomic_ref<Frame>(victim.slots[h % Local::Size]).load(std::memory_order_relaxed);
                if (auto hook = scheduler_steal_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook();   // a test holds the thief here, between its read of the first slot and the copies
                }
                uint32_t copied = first ? 1 : 0;
                if (first) {
                    for (; copied < n; ++copied) {
                        Frame f = sgcl::atomic_ref<Frame>(victim.slots[(h + copied) % Local::Size]).load(std::memory_order_relaxed);
                        if (!f) {
                            break;
                        }
                        sgcl::atomic_ref<Frame>(mine.slots[(mt + copied - 1) % Local::Size]).store(f, std::memory_order_release);
                    }
                }
                if (copied == n && victim.head.compare_exchange_strong(h, h + n, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    if (n > 1) {
                        mine.tail.store(mt + n - 1, std::memory_order_release);
                    }
                    return first;
                }
                // the copies let go of, or they would hold their frames.
                // Past this ring's tail only a thief whose head of this
                // ring is stale by a lap reads them (the same slot, an
                // index 256 lower), under its hazard, and its exchange
                // then fails: this ring's head has passed its index
                for (uint32_t i = 1; i < copied; ++i) {
                    sgcl::atomic_ref<Frame>(mine.slots[(mt + i - 1) % Local::Size]).store(nullptr, std::memory_order_relaxed);
                }
            }
        }

        SGCL_NOINLINE void Scheduler::_clear_dead_stack(Local& local) noexcept {
            uintptr_t here = (uintptr_t)&here;
            detail::os::hidden_call([](void*) {}, nullptr, _dead_stack_limit(local, here));
        }

        auto Scheduler::_find_work(Local& mine, bool credited) noexcept -> Frame {
            // The dead part of this worker's stack cleared first: the
            // frames of the task that just ran are below here, their
            // words the collector's conservative scan still sees, and
            // an object referenced only there would live until the
            // worker's next run over that region (a test saw a value
            // outlive its broadcast by a whole idle worker, under TSan
            // half the time). A few kilobytes, once per run out of
            // work, not per hop: a wake into the next slot never comes
            // through here. The ring's slots taken are nulled here too,
            // all of them: an idle worker holds no finished frame (and
            // an empty ring, cleared to its head, is what _steal fills)
            _clear_dead_stack(mine);
            _clear_taken(mine, mine.head.load(std::memory_order_acquire));
            if (!credited) {
                _spinning.fetch_add(1, std::memory_order_acq_rel);
            }
            Frame found;
            // found where a hand-over puts it, for this worker alone: from
            // a thread outside the pool, through this worker's inbox
            // (_hand_to_looker), or from the global queue to a worker that
            // was looking already (not one woken for it with a looker's
            // credit). Its taker, as the last looker, wakes the next
            // sleeper only for work it sees elsewhere (below)
            bool quiet = false;
            bool polled = false;   // found by this look's own poll of the reactor's queue (_poll)
            uint64_t now = cpu_ticks();
        look:
            mine.looking.store(true, std::memory_order_relaxed);
            const uint64_t until = now + ticks_of_microseconds(worker_spin_us.load(std::memory_order_relaxed));   // spin_until(), from the counter read above
            detail::Backoff<32> backoff;
            do {
                if (mine.has_inbox.load(std::memory_order_acquire)) {
                    if ((found = _inbox_take(mine, quiet))) {
                        break;   // a task of the reactor's queue, or of a thread outside the pool, handed here
                    }
                }
                if (auto f = _global->ready.try_pop()) {
                    found = std::move(*f);
                    quiet = !credited;
                    break;
                }
#if SGCL_REACTOR_IN_WORKERS
                // the reactor's queue, by the one holding the seat (or
                // taking it, free), before the other workers' rings: Go's
                // netpoll(0) in findrunnable, ahead of its steal. A worker
                // whose task has just waited on a descriptor looks here
                // first, where the event its own write brought (the other
                // end of a connection in this process) is, rather than
                // after a pass over every ring (DESIGN 884)
                if (_seated()) {
                    if ((found = _poll(mine))) {
                        polled = true;
                        break;
                    }
                }
#endif
                auto n = _active;   // the rings of this start's workers (the ones past them were emptied by _start)
                auto start = _random() % n;
                for (unsigned k = 0; k < n && !found; ++k) {
                    auto v = (start + k) % n;
                    if (v != _index) {
                        found = _steal(*_locals[v], mine);
                    }
                    if (mine.has_inbox.load(std::memory_order_relaxed)) {
                        break;   // handed a task: taken at the top of the round, before any other
                    }
                }
                if (found || _stop.load(std::memory_order_acquire)) {
                    break;
                }
                if (mine.has_inbox.load(std::memory_order_relaxed)) {
                    continue;
                }
                // the pauses watch the inbox: a task handed here is the
                // hand-over of a ping-pong's every hop (through the
                // reactor's queue, or from a thread outside the pool), and
                // a round ends only after every ring, the queue and the
                // pauses
                for (unsigned i = 0; i < backoff.pauses && !mine.has_inbox.load(std::memory_order_relaxed); ++i) {
                    os::spin_pause();
                }
                if (backoff.pauses < 32) {
                    backoff.pauses *= 2;
                }
            } while (cpu_ticks() < until);
            bool handed_quiet = false;
            if (Frame handed = _inbox_leave(mine, handed_quiet)) {
                if (found) {
                    _push_local(mine, std::move(found));   // the other one to the ring, where the next looker takes it (the cascade below wakes one when this was the last looker)
                    handed_quiet = false;
                }
                found = std::move(handed);
                quiet = handed_quiet;
                polled = false;
            }
            const auto looking = _spinning.fetch_sub(1, std::memory_order_acq_rel);
#if SGCL_REACTOR_IN_WORKERS
            // with work in hand the seat goes (a worker that runs a task
            // reads no queue); without, it is kept into the sleep, which
            // waits in the queue
            const bool unseated = found && _unseat();
#else
            const bool unseated = false;
#endif
#if SGCL_REACTOR_IN_WORKERS
            if (polled) {
                // A task this look's own poll of the reactor's queue gave
                // it, Go's netpoll(0) in findrunnable: no worker woken for
                // it, unless work waits elsewhere (the dispatch's others
                // on the global queue, a ring of an awake worker). The
                // seat given up stays free for the next look, this
                // worker's after the task: a worker woken to hold it would
                // look while this one runs and take the next event of the
                // same exchange, so a ping-pong over a connection would
                // run on two workers, each looking while the other runs,
                // twice the processor time and a wake now and then
                // (DESIGN 884). While no worker looks, the reactor's
                // thread watches the free seat (WatchPeriod), told here
                // when it does not watch.
                // Not while a worker was found away lately
                // (PollSeat::away_at, within WakeWindowUs): the reactor's
                // thread took the seat with no worker reading the queue for
                // a period, or a worker's run of a polled task, or its look
                // past the spin (here: this look went past `until` by more
                // than LateUs, with nothing to run but the poll's rounds),
                // was late. The one worker of the exchange was taken off
                // its core on a machine with more threads ready than
                // cores, or ran a long task. Then the task wakes a sleeper
                // to look, as before: with one worker away the serial
                // exchange stops until it is back (1.4 to 3 times slower
                // than two workers at a load above 30 on 24 cores), with
                // two the other one takes the next event. The counter's
                // read, one relaxed load on the line the poll has just
                // written and a plain store of the worker's own word
                // (DESIGN 884 point 5)
                std::atomic_thread_fence(std::memory_order_seq_cst);   // against the push's fence in _wake_one_if_none_looking, and the fence of _keep_looking after an unseat
                now = cpu_ticks();
                mine.polled_at = now;
                if (int64_t(now - until) > int64_t(ticks_of_microseconds(PollSeat::LateUs))) {
                    poll_seat.away_at.store(now, std::memory_order_relaxed);
                }
                if (now - poll_seat.away_at.load(std::memory_order_relaxed) < ticks_of_microseconds(PollSeat::WakeWindowUs) || _work_elsewhere()) {
                    _keep_looking();
                } else if (unseated && _seat_free()) {
                    poll_seat.wake_backstop();
                }
                return found;
            }
#endif
            if (looking == 1) {
                if (found) {
                    if (!quiet) {
                        _keep_looking();
                    } else {
                        // a hand-over (above): nobody woken for it, as a
                        // frame in the next slot wakes nobody (DESIGN 257,
                        // 855), unless work waits elsewhere or the seat at
                        // the reactor's queue is free (this worker's given
                        // up, or another's whose _keep_looking saw this one
                        // looking). A push that saw this worker looking and
                        // woke nobody is found by the look after the fence,
                        // as the last looker's leaving empty-handed finds
                        // it (below, DESIGN 279), and a seat given up while
                        // this worker looked by the look at the seat
                        std::atomic_thread_fence(std::memory_order_seq_cst);   // against the push's fence in _wake_one_if_none_looking, and the fence of _keep_looking after an unseat
                        if (_work_elsewhere() || _seat_free()) {
                            _keep_looking();
                        }
                    }
                } else if (!_stop.load(std::memory_order_acquire)) {
                    std::atomic_thread_fence(std::memory_order_seq_cst);   // against the push's fence in _wake_one_if_none_looking
                    if (_work_elsewhere()) {
                        _spinning.fetch_add(1, std::memory_order_acq_rel);
                        now = cpu_ticks();
                        goto look;
                    }
                }
            } else if (unseated) {
                _keep_looking();   // others were looking at the count: one of them takes the seat, or, gone since, sees it free (_keep_looking after its fence)
            }
            return found;
        }

        bool Scheduler::_work_elsewhere() const noexcept {
            if (!_global->ready.empty()) {
                return true;
            }
            const uint64_t active = _active >= MaxWorkers ? ~uint64_t(0) : (uint64_t(1) << _active) - 1;
            uint64_t awake = active & ~_sleepers.load(std::memory_order_acquire) & ~(uint64_t(1) << _index);
            while (awake) {
                const auto v = (unsigned)std::countr_zero(awake);
                awake &= awake - 1;
                if (_has_work(*_locals[v])) {
                    return true;
                }
            }
            return false;
        }

        auto Scheduler::_sleep(Local& local, Frame& found) noexcept -> Woken {
            auto bit = uint64_t(1) << _index;
#if SGCL_REACTOR_IN_WORKERS
        again:
            const bool seated = _seated();
            local.in_queue.store(seated, std::memory_order_relaxed);   // published by the bit's release
#else
            (void)found;   // only the reactor's queue gives one
#endif
            _sleepers.fetch_or(bit, std::memory_order_acq_rel);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (_has_work(local) || _work_elsewhere() || _stop.load(std::memory_order_acquire)
#if SGCL_REACTOR_IN_WORKERS
                || (!seated && poll_seat.enabled.load(std::memory_order_relaxed) && poll_seat.holder.load(std::memory_order_seq_cst) == PollSeat::Free)
#endif
            ) {
                if (_sleepers.fetch_and(~bit, std::memory_order_acq_rel) & bit) {
                    // the bit was still ours: nobody woke us
#if SGCL_REACTOR_IN_WORKERS
                    local.in_queue.store(false, std::memory_order_relaxed);
                    if (seated || poll_seat.holder.load(std::memory_order_relaxed) == PollSeat::Free) {
                        return Woken::look;   // a look keeps (or takes) the seat while it finds nothing
                    }
#endif
                    return Woken::none;
                }
                _take_credit(local);   // a wake is on its way
#if SGCL_REACTOR_IN_WORKERS
                local.in_queue.store(false, std::memory_order_relaxed);
#endif
                return Woken::credited;
            }
#if SGCL_REACTOR_IN_WORKERS
            if (seated) {
                alignas(16) unsigned char events[PollSeat::BufferBytes];
                const int n = poll_seat.wait(events, PollSeat::Capacity, true);
                bool credited = false;
                if (!(_sleepers.fetch_and(~bit, std::memory_order_acq_rel) & bit)) {
                    _take_credit(local);   // the waker's store comes before its trigger
                    credited = _spinning_credit_taken();
                }
                local.in_queue.store(false, std::memory_order_relaxed);
                if (n > 0) {
                    poll_seat.dispatch(events, n, found);
                    if (!found) {
                        found = _take_own(local);
                    }
                } else if (n < 0 && _unseat()) {
                    poll_seat.wake_backstop();   // the queue closed or failed: the reactor's thread sees to it
                }
                if (credited) {
                    return Woken::credited;
                }
                if (found) {
                    if (_unseat()) {
                        _keep_looking();
                    }
                    return Woken::none;
                }
                if (_stop.load(std::memory_order_acquire)) {
                    return Woken::none;
                }
                _clear_dead_stack(local);   // what the events' dispatch left below, before the sleep again (DESIGN 563)
                goto again;
            }
#endif
            while (local.park.load(std::memory_order_acquire) == 0) {
                sgcl::detail::parked([&] { local.park.wait(0, std::memory_order_acquire); });
            }
            local.park.store(0, std::memory_order_relaxed);
            return _spinning_credit_taken() ? Woken::credited : Woken::none;
        }

        void Scheduler::_keep_looking() noexcept {
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (_spinning.load(std::memory_order_relaxed) != 0) {
                return;
            }
            if (_wake_one()) {
                return;
            }
#if SGCL_REACTOR_IN_WORKERS
            if (poll_seat.enabled.load(std::memory_order_acquire) && poll_seat.holder.load(std::memory_order_seq_cst) == PollSeat::Free) {
                poll_seat.wake_backstop();
            }
#endif
        }

        bool Scheduler::_wake_one() noexcept {
            auto set = _sleepers.load(std::memory_order_acquire);
            while (set) {
                auto pick = set;
#if SGCL_REACTOR_IN_WORKERS
                const uint32_t h = poll_seat.holder.load(std::memory_order_relaxed);
                if (h - 1 < MaxWorkers) {
                    if (auto others = set & ~(uint64_t(1) << (h - 1))) {
                        pick = others;
                    }
                }
#endif
                auto i = (unsigned)std::countr_zero(pick);
                auto bit = uint64_t(1) << i;
                if (_sleepers.fetch_and(~bit, std::memory_order_acq_rel) & bit) {
                    _spinning.fetch_add(1, std::memory_order_acq_rel);
                    auto& l = *_locals[i];
                    l.park.store(1, std::memory_order_release);
#if SGCL_REACTOR_IN_WORKERS
                    if (l.in_queue.load(std::memory_order_relaxed)) {
                        poll_seat.wake_poller();
                        return true;
                    }
#endif
                    l.park.notify_one();
                    return true;
                }
                set = _sleepers.load(std::memory_order_acquire);
            }
            return false;
        }

        void Scheduler::_wake_all() noexcept {
            for (auto& l : _locals) {
                l->park.store(1, std::memory_order_release);
                l->park.notify_one();
            }
#if SGCL_REACTOR_IN_WORKERS
            if (poll_seat.enabled.load(std::memory_order_acquire)) {
                poll_seat.wake_poller();
            }
#endif
        }

        uint32_t Scheduler::_random() noexcept {
            static thread_local uint32_t x = 2463534242u ^ (uint32_t)(uintptr_t)&x;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            return x;
        }

        void WakeBatch::_flush() {
            struct Clear {   // the frames let go of, however the handing over ends: they are the queues' now, or lost with the memory
                WakeBatch& batch;
                ~Clear() {
                    auto frames = batch._frames();
                    for (unsigned i = 0; i < batch._n; ++i) {
                        frames[i].~Frame();
                    }
                    batch._n = 0;
                }
            } clear{*this};
            scheduler_instance()._enqueue_batch(_frames(), _n);
        }

        void ExecutorQueue::_dispatch(bool next) {
            Frame f = take();
            if (!f) [[unlikely]] {
                detail::Backoff<32> backoff;
                for (unsigned tries = 0; !f; ++tries) {
                    if (tries < 64) {
                        backoff();
                    } else {
                        std::this_thread::yield();
                    }
                    f = take();
                }
            }
            scheduler_instance().enqueue_on_workers(std::move(f), next);
        }

    }

    void scheduler::stop() {
        if (detail::runtime_exiting()) {
            return;   // the end of the program stopped everything already (runtime_exit)
        }
        struct Hold {   // the workers' timers start no timer thread from here to the end of the stop
            Hold() noexcept {
                detail::timers_held.fetch_add(1, std::memory_order_seq_cst);
            }

            ~Hold() {
                if (detail::timers_held.fetch_sub(1, std::memory_order_seq_cst) == 1) {
                    detail::scheduler_instance().resume_timers_if_running();
                }
            }
        };
        // The blocking pool first, while the timer thread, the reactor
        // and the workers still run: its stop waits for every job, and
        // a job may wait for a timer, an I/O or a task (one waiting on
        // a task's sleep never ended once the timer thread was gone)
        if (auto hook = detail::scheduler_stop_hook3.load(std::memory_order_acquire)) {
            hook();
        }
        Hold hold;   // from the timer thread's stop to the workers' join
        if (auto hook = detail::scheduler_stop_hook.load(std::memory_order_acquire)) {
            hook();
        }
        if (auto hook = detail::scheduler_stop_hook2.load(std::memory_order_acquire)) {
            hook();
        }
        detail::scheduler_instance().stop();
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void Scheduler::_make_queues(unique_ptr<Global>& made) {
            if (!_global) {
                try {
                    _locals.reserve(MaxWorkers);   // never reallocated: a thread that enqueues reads _locals[i] of a sleeper's bit without the lock (plain memory)
                } catch (const std::bad_alloc&) {   // plain memory refused: as managed memory's, the end (RULES §5; DESIGN 1145)
                    sgcl::detail::os::memory_refused("the scheduler's list of rings");
                }
                _global = std::move(made);
            }
        }
    }
}
