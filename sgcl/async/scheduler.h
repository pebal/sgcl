//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/concurrent/queue.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/detail/scheduler_core.h>   // IWYU pragma: export (the scheduler's class, which the library's units and its tests reach through this header)

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <chrono>
#include <coroutine>
#include <exception>
#include <new>
#include <thread>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        // The global queue of the scheduler (scheduler_core.h: Scheduler::Global)
        struct Scheduler::Global {
            concurrent::queue<Frame> ready;
        };

        // A worker's thread (scheduler_core.h: Scheduler::WorkerThread)
        struct Scheduler::WorkerThread
        : std::thread {
            using std::thread::thread;
        };

        inline Scheduler::~Scheduler() {
            stop();
        }

        // The singleton (scheduler_instance, scheduler_core.h): its destruction at
        // exit ends the runtime first (runtime_exit, below); a Scheduler of
        // a test's own does not

        // The dead stack below the caller zeroed, SGCL_WORKER_STACK_CLEAR
        // of it at most and never below `floor` (the thread's stack begin
        // and config::stack_guard_margin): what a thread of the library
        // that runs other code does before it parks (a thread of the
        // blocking pool before it idles, the timers' thread before its
        // sleep), so that the words the frames of what it just ran left
        // there — a job and its closure, a timer and what it kept — are
        // not seen by the collector's conservative scan of the parked
        // thread, keeping their objects alive until the thread's next run
        // over that region (Scheduler::_clear_dead_stack, the workers'
        // own). The reactor's thread runs the library's code alone, whose
        // tracked words are nulled as they die: nothing seen kept there
        SGCL_API SGCL_NOINLINE void clear_dead_stack(uintptr_t floor) noexcept;

        // The floor of clear_dead_stack for the calling thread
        SGCL_INLINE_HOT uintptr_t dead_stack_floor() noexcept {
            return detail::current_thread().stack_begin() + config::stack_guard_margin;
        }

        // The wakes of many tasks at once, gathered and handed to the
        // scheduler together (Go's injectglist and runqputbatch): a waker
        // that walks a list of waiters adds each frame it claims here
        // instead of enqueueing it, and flush() hands them all over in one
        // call (Scheduler::_enqueue_batch), where each enqueue was a look
        // at the thieves' head and a store of the tail on the line every
        // spinning worker steals from, or a node linked on the global
        // queue's contended tail from a thread that is no worker, and a
        // fence and a look at the sleepers after it. A frame whose header
        // names an executor is not gathered: it goes on the executor's
        // queue at once, as enqueue puts it. The waker does everything a
        // wake does to its waiter before the frame is added (the claim,
        // the words cleared), so a batch only moves the moment the frames
        // reach the queues: the tasks stay suspended until then, and none
        // of them can run and register again under the walk that is
        // waking it (the hang the broadcast's walk once had, broadcast.h:
        // _wake). A full batch hands its frames over and goes on
        // gathering; the destructor hands over what is left, so a waker
        // that ends in a throw loses none of the tasks it claimed. The
        // handing over may throw itself, the std::system_error of a
        // scheduler that cannot start its workers, but only once the
        // frames are on the global queue (_enqueue_starting), where they
        // wait for the next start; the destructor lets that error go. A
        // batch lives on a thread's stack, for a walk that wakes and
        // resumes nothing.
        //
        // A batch wakes one sleeper when none is looking, as one enqueue
        // does, and the workers that find its frames wake the next ones
        // as ever (Scheduler: _find_work); Go's injectglist wakes as many
        // as the batch has frames, and for tasks that run for a few
        // hundred nanoseconds that was the kernel's wakes paid for
        // nothing: sixteen subscribers woken with the workers asleep 1.6
        // us a round with one wake, 47 with sixteen, and with the workers
        // busy 7.7 us against 13.7 (measured).
        //
        // Only the broadcast's walk gathers. A walk whose every step is
        // itself the cost, a channel's close (a pop from the queue of its
        // waiters and a claim, some hundreds of nanoseconds a waiter)
        // and so a wait group's round and notify_all, lost by it: a task
        // handed over at its step starts on another worker while the walk
        // goes on, and one gathered waits for the end of the walk
        // (sixteen tasks woken by a wait group's round 12.1 to 15.3 us a
        // round from a task, 17.3 to 25.8 from a thread, notify_all 20.8
        // to 21.8; at sixty-four they gained 11, 3 and 6 per cent,
        // measured), where the broadcast's step is a compare-exchange and
        // the enqueue was three quarters of it.
        class WakeBatch {
        public:
            static constexpr unsigned Capacity = 32;

            WakeBatch() noexcept = default;
            WakeBatch(const WakeBatch&) = delete;
            WakeBatch& operator=(const WakeBatch&) = delete;

            SGCL_API ~WakeBatch();

            // The frame made ready, as enqueue(frame, false) makes it (to
            // the end of the queues): gathered, or on its executor's queue
            // at once
            SGCL_INLINE_HOT void add(tracked_ptr<FrameWord> frame) {
                scheduler_instance()._gather(*this, frame);
            }

            // What was gathered, to the scheduler; what follows is
            // gathered anew. A start of the workers that failed during the
            // walk (a full batch handed over, a strand's head; the frames
            // queued for the next start, Scheduler::_start_for) is thrown
            // here, the first one, after the rest is handed over: the walk
            // itself never stops at it, so every waiter it takes off its
            // list is woken (rule 5 of the module; DESIGN 1119)
            SGCL_INLINE_HOT void flush() {
                if (_n || _error) {
                    _finish();
                }
            }

            // The frames placed as Scheduler::DispatchScope says before
            // they are gathered (the reactor's events: each to the worker
            // that last ran it, or to the dispatching worker); the rest
            // are gathered as ever. Before the first add, in the scope
            SGCL_INLINE_HOT void affine() noexcept {
                _affine = true;
            }

        private:
            friend class Scheduler;
            using Frame = tracked_ptr<FrameWord>;

            static_assert(sizeof(Frame) == sizeof(uintptr_t));

            // The frames live in raw storage, made one by one as they
            // come: a tracked_ptr made is a check of the thread's
            // registration and a store with the barrier, and thirty-two
            // made and let go of at every walk, most of which wake nobody
            // (a broadcast's commit with every subscriber busy), cost
            // more than the batch saves on a small one
            SGCL_INLINE_HOT Frame* _frames() noexcept {
                return std::launder(reinterpret_cast<Frame*>(_storage));
            }

            SGCL_INLINE_HOT void _add(Frame& frame) {
                if (_n == Capacity) {
                    _flush_full();   // never throws: the frame below is stored whatever the hand-over met
                }
                new (&_storage[_n]) Frame(std::move(frame));
                ++_n;
            }

            SGCL_API void _flush();

            // The error of a hand-over kept for flush() (in a catch block:
            // the current exception), the first only; _add's hand-over of a
            // full batch, its error kept; flush()'s, the first error kept
            // rethrown after the rest is handed over
            SGCL_API void _keep_error() noexcept;
            SGCL_API void _flush_full() noexcept;
            SGCL_API void _finish();

            alignas(Frame) uintptr_t _storage[Capacity];   // words, not bytes: an array of chars on the stack gets the stack protector's canary, a nanosecond at every walk (a broadcast's send, 27.1 to 28.4 ns with no subscriber waiting)
            unsigned _n = 0;
            bool _affine = false;     // affine(): placed first (Scheduler::_place_dispatched)
            optional<std::exception_ptr> _error;   // the first error of a hand-over (_keep_error): a walk that meets none makes no exception_ptr
        };

        // A frame gathered, or on its executor's queue at once (enqueue).
        // The first of a batch wakes a sleeper when none is looking, as
        // its enqueue would have, before the rest of the walk and the
        // handing over: the wake through the kernel takes microseconds,
        // and the worker it brings finds the frames on the queues when it
        // looks, rather than being asked for only once the walk is done
        SGCL_INLINE_HOT void Scheduler::_gather(WakeBatch& batch, Frame& frame) {
            if (auto executor = frame_header(frame.get()).executor.get()) {
                try {
                    executor->push(std::move(frame), false);
                } catch (...) {   // a strand's head handed to workers that cannot start, queued for their next start: the walk goes on, flush() throws (DESIGN 1119)
                    batch._keep_error();
                }
                return;
            }
#if SGCL_REACTOR_IN_WORKERS
            if (batch._affine && _place_dispatched(frame)) [[unlikely]] {
                return;   // its last worker's inbox, or the dispatching worker's to run: nothing to wake
            }
#endif
            if (!batch._n) {
                _wake_one_if_none_looking();
            }
            batch._add(frame);
        }

        // The strand's turn: its count says a frame is queued, so one is
        // or is about to be linked; a take that finds none met a push
        // between its exchange and its link, and the turn waits for it
        // (spinning, then yielding the core: a producer preempted there
        // needs it back to finish)

        // What else scheduler::stop() stops, once started: the timer thread
        // (timer.h), the reactor thread (reactor.h), the blocking pool (blocking.h)
        SGCL_API extern constinit std::atomic<void (*)()> scheduler_stop_hook;
        SGCL_API extern constinit std::atomic<void (*)()> scheduler_stop_hook2;
        SGCL_API extern constinit std::atomic<void (*)()> scheduler_stop_hook3;
        // The reactor's stop at the end of the program, which wakes none of
        // its waits; set when the reactor is made (reactor.h)
        SGCL_API extern constinit std::atomic<void (*)()> reactor_exit_hook;

        // The first destructor of a singleton of the runtime (the others
        // find Exiting set and return): no start from here on, the starts
        // in progress waited for, and the runtime's threads joined, the
        // pool's first (its jobs may wait for tasks), then the workers
        // (their tasks for timers and I/O), the timers' thread and the
        // reactor's. Every thread these could start is started by now, its
        // hook stored before its start was counted out, and nothing starts
        // another: the set joined here is all there is. On the main thread
        // (exit), before any singleton is destroyed: each hook calls into a
        // live object
        SGCL_API void runtime_exit();
    }

    // The scheduler as the program sees it
    struct scheduler {
        // The number of worker threads: set_workers', else SGCL_WORKERS
        // from the environment (read once, at the first start), else
        // config::workers; 0 in any of them the hardware concurrency; at
        // most 64. The first call makes the scheduler
        SGCL_INLINE_HOT static unsigned workers() {
            return detail::scheduler_instance().workers();
        }

        // The number of workers from now on (0: the hardware concurrency),
        // over SGCL_WORKERS and config::workers. Before the first task it
        // is what the scheduler starts with; after it the workers are
        // stopped as stop() stops them, once the ready tasks have run,
        // and started again with the new number, the queues kept. Not
        // from a task (it joins the workers); a program sets it at a
        // quiet moment
        SGCL_INLINE_HOT static void set_workers(unsigned n) {
            detail::scheduler_instance().set_workers(n);
        }

        // How long a worker with nothing to run looks for work before it
        // sleeps in the kernel (a task made ready in that window costs no
        // wake), over SGCL_WORKER_SPIN_US and
        // config::worker_spin_microseconds; applies at once, workers
        // running or not
        SGCL_INLINE_HOT static void set_worker_spin(duration d) noexcept {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::nanoseconds(d)).count();
            detail::worker_spin_set.store(true, std::memory_order_relaxed);
            detail::worker_spin_us.store(us < 0 ? 0u : unsigned(std::min<long long>(us, 0xFFFFFFFFll)), std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT static duration worker_spin() noexcept {
            return std::chrono::microseconds(detail::worker_spin_us.load(std::memory_order_relaxed));
        }

        // Whether the calling thread is one of the workers
        SGCL_INLINE_HOT static bool on_worker() noexcept {
            return detail::Scheduler::on_worker();
        }

        // The queues as they are
        using statistics = detail::Scheduler::Statistics;

        SGCL_INLINE_HOT static statistics get_statistics() {
            return detail::scheduler_instance().statistics();
        }

        // Joins the workers and lets go of the queue: for a program that
        // wants its threads gone at a point of its own (the end of the
        // program does it); the next spawn starts the scheduler again
        SGCL_API static void stop();
    };

    // `co_await sgcl::async::yield()`: the task goes to the back of the queue and
    // the worker takes the next ready one
    struct [[nodiscard]] yield {
        SGCL_INLINE_HOT bool await_ready() const noexcept {
            return false;
        }

        template<class P>
        SGCL_INLINE_HOT void await_suspend(std::coroutine_handle<P> h) {
            detail::enqueue(detail::frame_of(h), false);
        }

        SGCL_INLINE_HOT void await_resume() const noexcept {
        }
    };
}
