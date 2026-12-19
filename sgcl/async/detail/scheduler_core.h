//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The scheduler's class and the bodies of the calls async/coroutine.h declares (enqueue, enqueue_quiet, on_worker,
// transfer_from, transfer_to, go_on), which coroutine.h exports: a program that awaits a task through any header
// that hands one out links without sgcl/async/scheduler.h (DESIGN 1104). Without <thread>, <chrono>,
// core/duration.h and concurrent/queue.h, which scheduler.h adds with the rest of the scheduler (the global queue,
// the workers' threads, the program's settings)
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/ticks.h>
#include <sgcl/core/detail/unique_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <bit>
#include <cassert>
#include <coroutine>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

// SGCL_REACTOR_IN_WORKERS (core/detail/settings.h, in the link-time tag):
// the reactor's queue read by the workers themselves (kqueue: macOS,
// FreeBSD), as Go's netpoll is: a worker with nothing to run waits in the
// kernel's queue of the descriptors instead of on its own word, and runs
// the first task an event makes ready, with no thread between
// (detail::PollSeat). 0: the reactor's thread alone reads the queue and
// wakes a worker for each task. A definition of the build wins, the
// library's and its programs' alike

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        class Scheduler;
        class WakeBatch;

        // The singleton, once made (one per process, the library's:
        // src/async/scheduler.cpp); the reference inline, a load per call
        // (two calls per co_await of a task: async.await +4% out of line)
        SGCL_API extern constinit std::atomic<Scheduler*> scheduler_singleton;
        SGCL_API Scheduler& make_scheduler_instance() noexcept;

        SGCL_INLINE_HOT Scheduler& scheduler_instance() noexcept {
            if (Scheduler* s = scheduler_singleton.load(std::memory_order_acquire)) [[likely]] {
                return *s;
            }
            return make_scheduler_instance();
        }
        void resume_frame(const tracked_ptr<FrameWord>& frame);   // below, inline

#if SGCL_REACTOR_IN_WORKERS
        // The seat at the reactor's queue (reactor.h): who reads the
        // kernel's events now. One holder at a time, so that one thread
        // sleeps in the queue (the kernel wakes every thread asleep in a
        // kqueue for an event, and one of them gets it): a worker with
        // nothing to run (it polls the queue between its looks for work,
        // and waits in it instead of on its word when it sleeps, taking
        // the events and running the first task they make ready itself),
        // or the reactor's thread, when every worker is busy (it takes
        // the events and wakes workers for them, as it always did), or
        // nobody for a moment. The rule that keeps someone reading:
        // a seat that is free has a worker looking for work (which takes
        // it at its next look, or at its sleep), or a worker woken to look,
        // or the reactor's thread watching it, which takes it when no
        // worker has read the queue for a while (Scheduler::_keep_looking,
        // reactor.h: _watch). The reactor's thread gives the seat up after
        // an event when workers look, and keeps it when none does.
        // The reactor sets the calls once (its constructor) and `enabled`
        // while its queue is open; the scheduler only reads them
        struct PollSeat {
            static constexpr uint32_t Free = 0;
            static constexpr uint32_t Reactor = 0xFFFF;    // a worker holds it as its index + 1
            static constexpr int Capacity = 32;            // the events a worker takes from the kernel at once
            static constexpr size_t BufferBytes = 1024;    // their room on the worker's stack (the reactor checks the kernel's struct fits)
            // A worker found away (away_at, below): the reactor's thread took
            // the seat free with no worker reading the queue for a period
            // (reactor.h: _watch), or a worker's run of the task its poll
            // gave it, or its look past the spin, lasted more than LateUs
            // (Scheduler::_find_work). The worker was off its core (more
            // threads ready than cores, a quota) or in a long task. For
            // WakeWindowUs after it a task a look's own poll gives its
            // worker wakes a sleeper to look, as every found task did
            // before DESIGN 884: a second worker looking keeps an exchange
            // going while the first is away. Measured (DESIGN 884 point 5):
            // the take-over alone misses most stalls of a machine loaded
            // past its cores, and so does a bound of 1 ms (load 37 to 42:
            // 21.5 to 23.3 us a round trip against base's 17.7 to 18.9),
            // while 500 us, 200 us and 100 us give base's figure (17.0 to
            // 18.3) and 500 us the least processor time of the three; a
            // window of 10 ms falls back to the serial form where the
            // stalls recur every 10 to 100 ms, 100 ms not, and one of 1 s
            // (with the bound of 1 ms) gives nothing more
            static constexpr uint64_t WakeWindowUs = 100000;
            static constexpr uint64_t LateUs = 500;

            std::atomic<uint32_t> holder = {Reactor};
            [[maybe_unused]] unsigned char _pad0[config::cache_line_size - sizeof(std::atomic<uint32_t>)] = {};
            std::atomic<uint32_t> inside = {0};            // workers in a call of `wait` (the reactor's stop waits for none)
            std::atomic<uint32_t> polls = {0};             // the calls of `wait` so far: the reactor's thread watches it move (its backstop, reactor.h: _watch)
            std::atomic<uint64_t> away_at = {0};           // the processor's counter (ticks.h) when a worker was last found away (above); 0 before the first time. Read by the look's polled path (WakeWindowUs): on the line `polls` is on, which that path has just written
            [[maybe_unused]] unsigned char _pad1[config::cache_line_size - 2 * sizeof(std::atomic<uint32_t>) - sizeof(std::atomic<uint64_t>)] = {};
            std::atomic<bool> enabled = {false};           // the reactor's queue open to the workers
            // The kernel's events into `events` (at most `capacity`):
            // their count, 0 for none (a poll) or an interrupted wait, -1
            // when the queue is closed to the workers or has failed
            int (*wait)(void* events, int capacity, bool block) noexcept = nullptr;
            // The events taken: the first task made ready into `first`
            // (an executor's goes to its executor), the rest to the queues
            void (*dispatch)(void* events, int n, tracked_ptr<FrameWord>& first) = nullptr;
            void (*wake_poller)() noexcept = nullptr;      // the worker asleep in the queue woken
            void (*wake_backstop)() noexcept = nullptr;    // the reactor's thread told the seat is free with every worker busy (it watches, and takes it when no worker reads the queue for a while)
        };

        SGCL_API extern constinit PollSeat poll_seat;
#endif

        // How long a worker (and an executor's thread) with nothing to run
        // looks for work before it sleeps, in microseconds: set by
        // scheduler::set_worker_spin, else SGCL_WORKER_SPIN_US read at the
        // scheduler's first start, else config::worker_spin_microseconds.
        // A plain word read on the way to sleep, never on a task's path
        SGCL_API extern constinit std::atomic<unsigned> worker_spin_us;
        SGCL_API extern constinit std::atomic<bool> worker_spin_set;

        // SGCL_WORKER_SPIN_US read into worker_spin_us, once in the
        // process and unless set_worker_spin came first: by the
        // scheduler's first start and by the blocking pool's first use,
        // whose threads and waits spin the same window (blocking.h)
        SGCL_API void resolve_worker_spin() noexcept;

        // The deadline of a spin, on the processor's counter (ticks.h): a
        // read of it costs a few cycles, where the system's clock is a call
        // (mach_continuous_time on macOS, about a hundred nanoseconds, which
        // the spins read at every round, some sixty rounds in 20 us). The
        // time spun is the same; the program's timeouts stay on sgcl::clock
        SGCL_INLINE_HOT uint64_t spin_until() noexcept {
            return cpu_ticks() + ticks_of_microseconds(worker_spin_us.load(std::memory_order_relaxed));
        }

        // The queue of an executor or a strand (executor.h): a managed
        // object the executor holds through a root and every frame on it
        // through its header (coroutine.h: FrameHeader), and what
        // Scheduler::enqueue routes such a frame to. An executor's queue is
        // run by the thread that runs the executor and by no other: run()
        // pops and resumes, and parks on the queue's own word when it is
        // empty, after a spin of config::worker_spin_microseconds, as a
        // worker spins before it sleeps; a push wakes it, and so does
        // stop(), a wake that carries no work. A strand's queue is run by
        // the workers, one frame at a time, in the order of the pushes:
        // `pending` counts the frames queued and the one running, the
        // push that takes it from zero hands the head of the queue to the
        // workers, and the worker whose run of a strand's frame ended
        // (resume_frame: the coroutine suspended, finished, or moved to
        // another executor) hands the next; between the two nothing of
        // the strand runs anywhere. A frame's run ends at its next
        // suspension, so a task that waits leaves the strand to the next
        // task and, woken, comes back through the queue, behind whoever
        // is queued by then.
        //
        // The queue is Vyukov's intrusive one for many producers and one
        // consumer, linked through the frames themselves (FrameHeader::
        // next), so a push allocates nothing: a producer nulls its frame's
        // link, exchanges the tail for it and links the frame it got
        // after the one it got; the consumer walks from the head. A queue
        // that goes empty keeps a frame of its own, the stub (a buffer of
        // a header and nothing else), so that the last frame can be taken
        // with a successor behind it: the consumer that reaches the last
        // frame pushes the stub after it and takes the frame, and steps
        // over the stub when it meets it at the head. Every frame queued
        // is held by the link before it (the first one by the head), each
        // a tracked word stored through the barrier; the tail is a raw
        // word, which holds nothing and need not, as whatever it names is
        // held otherwise: the stub by the queue, a frame linked by the
        // link before it, and a frame between the exchange and its link
        // by the producer's own pointer, which it holds through the push.
        // The frame a producer got from the exchange is safe to write to
        // for the same reason: it is still queued, since the consumer takes
        // a frame only when it has a successor or is the tail, and it has
        // neither until that producer links it. The consumer takes a frame
        // and nulls its link, so a frame off the queue holds nothing of it
        // and is ready to be pushed again, here or elsewhere.
        // One consumer at a time: an executor's is the thread of its run()
        // or poll(), one at a time (`running`), and a strand's is whoever
        // holds its turn, the push that took `pending` from zero or the
        // worker whose run ended with more queued, each after the last
        // (the hand-off of the frame to the workers orders one turn before
        // the next, and `pending` orders a turn after the one that took it
        // to zero). The price of the shape is one window where it is not
        // lock-free: a producer between its exchange and its link has cut
        // the list, and the frames linked behind it wait for its store;
        // the consumer waits for it (a strand's turn, which knows there is
        // a frame), or looks again later (an executor's thread, whose park
        // does not sleep on a list that is not empty). Two instructions,
        // unless the producer is preempted between them.
        struct ExecutorQueue {
            using Frame = tracked_ptr<FrameWord>;

            SGCL_INLINE_HOT explicit ExecutorQueue(bool strand) noexcept
            : _stub(_make_stub())
            , _head(_stub)
            , strand(strand)
            , _tail(_stub.get()) {
            }

            // A frame made ready on this executor
            SGCL_INLINE_HOT void push(Frame frame, bool next) {
                _push(frame.get());
                if (strand) {
                    if (pending.fetch_add(1, std::memory_order_acq_rel) == 0) {
                        _dispatch(next);   // idle until now: the head to the workers
                    }
                } else {
                    pushes.fetch_add(1, std::memory_order_release);
                    _wake();
                }
            }

            // An executor: stop() called; the thread parked on the queue
            // woken to see it
            SGCL_INLINE_HOT void stop() noexcept {
                stopping.store(true, std::memory_order_seq_cst);
                _wake();
            }

            // A strand: the run of one of its frames ended; the next one
            // to the workers, if any is queued
            SGCL_INLINE_HOT void run_ended() {
                if (pending.fetch_sub(1, std::memory_order_acq_rel) > 1) {
                    _dispatch(false);
                }
            }

            // An executor's thread: the next frame, spinning a while on
            // an empty queue and parking then; null when a stop() came, or
            // for a wake that found nothing (the caller asks again)
            // (inline: a frame there is one take(), no spin's deadline
            // read; async.exhop +4.6% out of line)
            SGCL_INLINE_HOT Frame pop() noexcept {
                if (auto f = take()) [[likely]] {
                    return f;
                }
                return _pop_wait();
            }

            // The consumer's: the first frame, counted as taken, or null
            // when none is linked (the queue empty, or a push under way)
            SGCL_INLINE_HOT Frame take() noexcept {
                auto stub = _stub.get();
                if (_head.get() == stub) {
                    if (!_link(stub).load(std::memory_order_acquire)) {
                        return Frame();
                    }
                    _head = _link(stub);    // the stub stepped over
                    _link(stub) = nullptr;  // and holding nothing while it is off the list
                }
                auto head = _head.get();
                if (!_link(head).load(std::memory_order_acquire)) {
                    if (_tail.load(std::memory_order_acquire) != head) {
                        return Frame();   // a push under way: the next link lands in a moment
                    }
                    _push(stub);          // the last frame: the stub behind it, so that it can go
                    if (!_link(head).load(std::memory_order_acquire)) {
                        return Frame();   // a push came in between, before the stub: its link lands in a moment
                    }
                }
                Frame f = _head;
                _head = _link(head);
                _link(head) = nullptr;
                ++taken;
                return f;
            }

        private:
            Frame _stub;                           // the queue's own frame, on the list whenever the list has no other
            Frame _head;                           // the consumer's: the first frame, or the stub

        public:
            uint32_t taken = 0;                    // the pops so far (the consumer's alone)
            std::atomic<bool> stopping = {false};  // an executor: stop() called, the run in progress or the next one returns
            std::atomic<bool> running = {false};   // an executor: a run() or a poll() in progress
            const bool strand;

        private:
            // The consumer's words above, the producers' below, a cache
            // line apart (concurrent::queue: padding, not alignas). Never
            // read: its bytes are the distance against false sharing, and
            // -Wextra's "private field is not used" is told so
            [[maybe_unused]] unsigned char _pad[config::cache_line_size - 2 * sizeof(Frame) - sizeof(uint32_t) - 3 * sizeof(bool)] = {};
            std::atomic<FrameWord*> _tail;         // the producers': the last frame, or the stub (raw: whatever it names is held otherwise)
            std::atomic<uint32_t> _parked = {0};   // an executor: its thread asleep in pop(), or about to be

        public:
            std::atomic<uint32_t> pushes = {0};    // an executor: the pushes so far; with `taken`, what a poll has to run
            std::atomic<size_t> pending = {0};     // a strand: the frames queued, plus the one running

        private:
            SGCL_INLINE_HOT static FrameLink& _link(FrameWord* frame) noexcept {
                return frame_header(frame).next;
            }

            // A frame of the queue's own: a header and nothing else
            SGCL_INLINE_HOT static Frame _make_stub() noexcept {
                auto words = Maker<FrameWord[]>::make_tracked_data(FrameHeaderWords).release();
                return unique_ptr<FrameWord>(UniquePtr<FrameWord>(words));
            }

            // The frame at the tail. The exchange is seq_cst, as is the
            // park's look at the tail after its store to `_parked`: one of
            // the two sees the other (_wake)
            SGCL_INLINE_HOT void _push(FrameWord* frame) noexcept {
                _link(frame) = nullptr;
                auto prev = _tail.exchange(frame, std::memory_order_seq_cst);
                _link(prev).store(frame, std::memory_order_release);
            }

            // Nothing queued, and no push under way: the stub alone, at
            // both ends
            SGCL_INLINE_HOT bool _empty() const noexcept {
                auto stub = _stub.get();
                return _head.get() == stub && _tail.load(std::memory_order_seq_cst) == stub;
            }

            // The executor's thread asleep until a push or a stop: counted
            // as parked before its last look at the queue and at the stop,
            // so that a push or a stop after that look sees it (_wake).
            // A queue that is not empty but has nothing to take has a push
            // under way: the thread yields and looks again
            SGCL_API void _park() noexcept;

            // pop()'s wait: the spin of config::worker_spin_microseconds,
            // then parked
            SGCL_API Frame _pop_wait() noexcept;

            // A push or a stop: the thread woken if it is parked. The load
            // spares a push the exchange when nobody sleeps, which is the
            // rule while the thread runs or spins
            SGCL_INLINE_HOT void _wake() noexcept {
                if (_parked.load(std::memory_order_seq_cst) && _parked.exchange(0, std::memory_order_acq_rel)) {
                    _parked.notify_one();
                }
            }

            SGCL_API void _dispatch(bool next);   // below Scheduler: the head of the queue to the pool's queues
        };

        // The scheduler of the tasks (coroutine.h: task): worker threads,
        // one per core, each with a queue of its own of the coroutines
        // ready to run, and one global queue behind them. A coroutine is
        // made ready by enqueue: a task spawned, a task resumed by a
        // channel (channel.h: Waiter::wake), a task whose awaited task is
        // done, a task that yields; whoever makes it ready returns at
        // once, and a worker runs it, on its own stack, to the coroutine's
        // next suspension. A coroutine that waits is nowhere: a frame on
        // the managed heap and a word on some list, no thread held, so a
        // worker serves as many tasks as are ready. A ready frame is held
        // by the queue's word (the frame of a detached task has no other
        // holder) and, while it runs, by the worker's stack; the handle
        // is computed from the frame's address (coroutine.h: handle_of),
        // so a queue's entry is one word. The queues live in managed objects
        // the scheduler owns, the scheduler itself being a static.
        //
        // The shape is Go's: a worker that makes a coroutine ready puts it
        // on its own queue, and the one it wakes (a receiver served, a
        // task awaited) into its `next` slot, to run as soon as the
        // current coroutine suspends, on the same core, with the cache
        // warm (the rendezvous of two tasks never leaves the worker);
        // a thread that is not a worker hands it to a worker that looks
        // for work, the one that ran it last when it looks, through that
        // worker's inbox (the taker wakes nobody for it, as for its next
        // slot), and puts it on the global queue when none looks. A
        // worker with nothing of its own takes from the global queue,
        // then steals half of another worker's queue; one that finds
        // nothing looks for config::worker_spin_microseconds and sleeps.
        // A worker is woken by an enqueue only when none is looking
        // (spinning) and one sleeps, and a spinning worker that finds
        // work wakes the next sleeper, so that there is one looking
        // while work keeps coming and none burning a core when it does
        // not; the last looker that takes a task a thread outside the
        // pool handed it, or one of the global queue while it was looking
        // already (not woken for it), wakes the next only when it sees
        // more work, or the seat at the reactor's queue free (_find_work).
        // The one that wakes a sleeper counts it as looking before
        // it is (the credit the woken worker takes over), so that the
        // enqueues in between wake no more; the sleepers are a set of
        // bits, one per worker, so that a wake is of a worker that is
        // asleep, on its own word, and never of nobody. The local queue is a ring the owner pushes to by a store of its tail
        // and pops from by a compare-exchange of its head, and thieves pop from with a
        // compare-exchange on its head, a read of the entries validated
        // by that exchange (an entry cannot be overwritten before the
        // head has passed it), each entry read under the thief's hazard
        // pointer (an atomic_ref's load: DESIGN 1132) and every entry
        // written through an atomic_ref's store, the owner's and a thief's
        // into its own ring alike (DESIGN 1143); a ring that is full
        // spills to the global queue. The words of the entries taken are nulled by the owner,
        // a batch at a time and all of them when it runs out of work
        // (_clear_taken), so that a finished task's frame is not held by
        // a slot the ring has not come round to.
        //
        // One scheduler per process, started on the first enqueue,
        // stopped when the program ends or by scheduler::stop(): the
        // workers are joined then, so a task that never suspends never
        // lets the program end, as a thread would not; the next enqueue
        // starts it again.
        // What a worker calls with its index on its way to sleep, when set:
        // the batches slog's buffered loggers hold for the worker, written
        // (slog/detail/output.h). One relaxed load in the worker's loop
        SGCL_API extern constinit std::atomic<void (*)(unsigned)> worker_idle_hook;

        // Asked by the start with a worker's index before its thread is
        // made, when set: a test's way to have the start fail as
        // std::thread's does. True refuses that worker's thread, and the
        // start throws the std::system_error a refused thread gives
        // (thread_memory.h: throw_refused_thread); the hook itself throws
        // nothing (DESIGN 1500). tests/async/scheduler.cpp and the tests of
        // the wakes (tests/common/refused_start.h)
        SGCL_API extern constinit std::atomic<bool (*)(unsigned) noexcept> scheduler_start_test_hook;

        // Called by a start of the workers, when set, before it makes a
        // queue or a ring, which it does before it takes its lock (RULES
        // 3.8): a test's way to force a full collection at that point,
        // whose sweep wakes a task and so starts the workers too (DESIGN
        // 686); it throws nothing (DESIGN 1500)
        SGCL_API extern constinit std::atomic<void (*)() noexcept> scheduler_room_test_hook;

        // A scheduler::stop() in progress (a count: two may overlap): a
        // timer a worker adds meanwhile waits in its heap and starts no
        // timer thread (timer.h: _start), so that the stop, which joins the
        // timer thread before the workers, does not return with one that a
        // worker still running started again. Such a timer marks the timers
        // deferred, and the workers' next start starts the timer thread
        // again (timers_resume_hook, set by timer.h), as it runs the frames
        // queued meanwhile; or the end of the stop does, when the workers
        // run again by then (started by another thread). Another thread's
        // timer (a plain thread's sleep, a job of the blocking pool) starts
        // the thread as before: nothing else would fire it
        SGCL_API extern constinit std::atomic<unsigned> timers_held;
        SGCL_API extern constinit std::atomic<bool> timers_deferred;
        SGCL_API extern constinit std::atomic<void (*)()> timers_resume_hook;

        // Wakes that throw nothing, for the life of the object: a wake
        // that has to start the workers and cannot (std::system_error)
        // has queued its frame first (Scheduler::_enqueue_starting), and
        // in this scope the error is let go of, so the task runs at the
        // next start. What a destructor that wakes tasks puts around the
        // wakes (the end of a task_group, of a shared_mutex's writer
        // guard): a destructor cannot throw, and every wake of a list is
        // done, where a throw would leave the rest of the list asleep
        SGCL_API extern thread_local constinit unsigned quiet_wakes;

        // The end of the program (DESIGN 478). The runtime's singletons
        // (the scheduler, the reactor, the timers, the blocking pool) are
        // function-local statics, destroyed at exit in the reverse order of
        // their construction, while tasks may still be parked in them or
        // running. The first of their destructors to run calls
        // runtime_exit(), which sets Exiting, waits for every start of a
        // thread in progress to finish (RuntimeStart), and joins the
        // runtime's threads: the blocking pool's (the jobs queued run to
        // their end, but when every thread left is in a call that waits on
        // another party, a terminal's or a FIFO's read or write, the
        // threads are let go of and a job still queued then never runs:
        // io/file.h, DESIGN 911), the workers (what is ready runs until it
        // suspends), the timers' thread and the reactor's, the reactor's without
        // waking its waits (a task parked at exit stays parked, as a
        // goroutine does when main returns). No start succeeds from then
        // on, so no thread of the runtime runs while a singleton is
        // destroyed, and the rest of the exit is the main thread's alone:
        // the paths it may take into a destroyed singleton look at
        // Exiting before any lock (runtime_exiting) and lock nothing. A
        // frame made ready is dropped (enqueue_on_workers); a task's wait
        // for I/O, a timer or a blocking job leaves it parked; a thread's
        // I/O wait ends cancelled, its timer at once, its blocking job
        // runs on it. A word with no destructor, valid through every
        // static destructor: the Exiting bit and, from RuntimeStartUnit
        // up, the starts in progress
        SGCL_API extern constinit std::atomic<uint32_t> runtime_state;
        inline constexpr uint32_t RuntimeExiting = 1;
        inline constexpr uint32_t RuntimeStartUnit = 1u << 8;

        // Whether the program is ending (runtime_exit has begun): one load,
        // on paths that already lock or start a thread
        SGCL_INLINE_HOT bool runtime_exiting() noexcept {
            return runtime_state.load(std::memory_order_acquire) & RuntimeExiting;
        }

        // The start of a thread of the runtime (the workers, the reactor's,
        // the timers', the pool's), with the lock it is made under and the
        // hook that stops it: counted while it runs, so that runtime_exit()
        // waits for it and then finds the thread and the hook, and refused
        // (false) once the program is ending. Two atomic operations on a
        // path that makes a thread
        class RuntimeStart {
        public:
            SGCL_INLINE_HOT RuntimeStart() noexcept
            : _in(!(runtime_state.fetch_add(RuntimeStartUnit, std::memory_order_seq_cst) & RuntimeExiting)) {
                if (!_in) {
                    runtime_state.fetch_sub(RuntimeStartUnit, std::memory_order_release);
                }
            }

            SGCL_INLINE_HOT ~RuntimeStart() {
                if (_in) {
                    runtime_state.fetch_sub(RuntimeStartUnit, std::memory_order_release);
                }
            }

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return _in;
            }

            RuntimeStart(const RuntimeStart&) = delete;
            RuntimeStart& operator=(const RuntimeStart&) = delete;

        private:
            bool _in;
        };

        SGCL_API void runtime_exit();   // scheduler.h, after the stop hooks: what the first destructor of a singleton calls

        class QuietWakes {
        public:
            SGCL_INLINE_HOT QuietWakes() noexcept {
                ++quiet_wakes;
            }

            SGCL_INLINE_HOT ~QuietWakes() {
                --quiet_wakes;
            }

            QuietWakes(const QuietWakes&) = delete;
            QuietWakes& operator=(const QuietWakes&) = delete;
        };

        class Scheduler {
        public:
            using Frame = tracked_ptr<FrameWord>;

            // A worker's queues, a managed object: the ring, its head
            // (thieves and the owner, a compare-exchange) and tail (the
            // owner, a store), and the next slot (the owner alone).
            // The words every looking worker reads (head and tail, in each
            // round over all the rings) a line apart from the ones the
            // owner writes on every hand-over (next) and from the ring:
            // on one line, each look pulled the owner's line away and its
            // next write waited for it back, and where the lines fell
            // depended on where the object did (a rendezvous between four
            // tasks 360 or 250 ns per item from one build to the next, a
            // word added to this struct enough to move it: DESIGN 454).
            // Padding rather than alignas, as in concurrent::queue: the
            // fields lie a line apart wherever the object starts
            struct Local {
                static constexpr uint32_t Size = 256;
                static constexpr uint32_t ClearBatch = 16;   // the slots taken nulled this many at a time (_clear_taken)

                std::atomic<uint32_t> head = {0};
                std::atomic<uint32_t> tail = {0};
                unsigned char _pad0[config::cache_line_size - 2 * sizeof(std::atomic<uint32_t>)] = {};
                Frame next;
                Frame running;                      // the frame a transfer runs (_transfer_to), held until the loop's resume returns; null between them
                uintptr_t top = 0;                  // the address of the frame the loop runs at its outermost level, as an integer (an identity, never a reference): the one frame that may transfer (_transfer_from)
                uint32_t chain = 0;                 // hand-overs in a row (runs of `next`, transfers) since the ring's last turn (_run, _transfer_from)
                uint32_t mark = 0;                  // this worker in a frame's header (index + 1, _resume)
                std::atomic<uint32_t> park = {0};   // the worker's own wake word: 1 = woken with the credit of a looking worker
                uint32_t cleared = 0;               // the owner's: every slot below this index nulled since it was taken
                uintptr_t stack_floor = 0;          // the lowest address the worker's stack may be cleared to (_clear_dead_stack)
                uint64_t polled_at = 0;                 // the processor's counter (an 8-aligned slot, so the padding below counts it: review R1 of DESIGN 884) when the last look ended with a task its own poll gave (_find_work); 0 once the worker is out of work again (_run, before its next look or sleep): a run longer than PollSeat::LateUs says the worker was away
                Frame inbox;                        // a task handed to this worker while it looks, by the one handling the reactor's events or by a thread outside the pool (_hand_to; under inbox_lock)
                std::atomic<uint32_t> inbox_lock = {0};
                std::atomic<bool> in_queue = {false};   // asleep in the reactor's queue, not on `park` (written before the bit among the sleepers, read by the waker that takes the bit)
                std::atomic<bool> looking = {false};    // in _find_work: a task may be handed to it (set and cleared by the owner, cleared under inbox_lock)
                std::atomic<bool> has_inbox = {false};  // the inbox holds a task: the owner's look at it in every round
                bool inbox_quiet = false;               // the inbox's task came from a thread outside the pool (_hand_to_looker): its taker, the last looker, wakes nobody unless work is seen elsewhere (under inbox_lock; DESIGN 855)
                uint32_t depth = 0;                     // transfers made since the loop last resumed a frame (_resume, _transfer_to): the resume frames a compiler without the tail call nests on this stack, at most TransferDepth
                unsigned char _pad1[config::cache_line_size - 3 * sizeof(Frame) - 6 * sizeof(uint32_t) - 2 * sizeof(uintptr_t) - 3 * sizeof(std::atomic<bool>) - sizeof(bool) - sizeof(uint64_t)] = {};
                Frame slots[Size];
            };
            static_assert(sizeof(Local) == 2 * config::cache_line_size + Local::Size * sizeof(Frame),
                          "Local: the owner's fields and the ring two lines apart; a field added without its padding moves the ring");

            static constexpr unsigned MaxWorkers = 64;   // the bits of the set of sleepers
            static constexpr uint32_t NextChain = 61;   // the hand-overs a worker runs in a row before its ring gets a turn (_run), as the global queue gets one every 61 runs
            static constexpr uint32_t TransferDepth = 64;   // the transfers a worker makes before its loop resumes a frame again (_transfer_from): the bound of the stack a chain of awaits takes where the compiler gives no tail call

            // The global queue (concurrent::queue), defined in scheduler.h: apart, so that this header needs
            // neither <thread> nor the queue's header, and a program reaches the scheduler's hot calls through
            // async/coroutine.h at the cost of this header alone (DESIGN 1104). The hot paths push to it only
            // through _push_global, out of line
            struct Global;

            ~Scheduler();   // scheduler.h: stop()

            // The workers joined; the queues stay, and what is on them
            // (ready, not yet run) runs at the next start, as does a frame
            // made ready meanwhile. A task suspended in a wait stays so
            // until something makes it ready (a program stops the
            // scheduler when nothing runs)
            SGCL_API void stop();

            // The coroutine made ready: on its executor's queue when it has
            // one (executor.h: the frame's header says so; the executor's
            // thread, or a worker in the strand's turn, runs it), else on
            // this worker's queue (next, or at the end), or on the global
            // queue from any other thread. Every path that makes a frame
            // ready comes here (a spawn, a channel's wake, a timer, a task
            // done, a yield), which is what makes a task's executor stick
            // Quiet: the enqueue of a noexcept call (a task's end, a race's
            // call), as in a QuietWakes scope: a start of the workers that
            // fails is let go of, the frame queued for the next start
            template<bool Quiet = false>
            SGCL_INLINE_HOT void enqueue(Frame frame, bool next) {
                if (auto executor = frame_header(frame.get()).executor.get()) {
                    if constexpr (Quiet) {
                        QuietWakes quiet;   // a strand's push may hand its head to the workers
                        executor->push(std::move(frame), next);
                    } else {
                        executor->push(std::move(frame), next);
                    }
                    return;
                }
                enqueue_on_workers<Quiet>(std::move(frame), next);
            }

            // The pool's own queues: what a strand hands its frames to
            template<bool Quiet = false>
            void enqueue_on_workers(Frame frame, bool next) {
                if (!_running.load(std::memory_order_acquire)) [[unlikely]] {
                    if (!_start_for(&frame, 1, Quiet)) {
                        return;   // queued for the next start
                    }
                }
                if (auto local = _local) {
                    if (next) {
                        if (!local->next) {
                            // a hand-over to this worker, run when the running
                            // coroutine suspends: nobody else can take it (the
                            // next slot is not stolen from), so nobody is woken
                            local->next = std::move(frame);
                            return;
                        }
                        _push_local(*local, local->next);   // the one waiting to run next goes to the end, where others take it: the wake below
                        local->next = std::move(frame);
                    } else {
                        _push_local(*local, std::move(frame));
                    }
                } else {
                    if (_placed_off_the_workers(frame)) {
                        return;   // a looking worker's inbox, or the dispatching worker's to run: nothing to wake
                    }
                    _push_global(std::move(frame));
                }
                _wake_one_if_none_looking();
            }

            SGCL_INLINE_HOT static bool on_worker() noexcept {
                return _local != nullptr;
            }

            // The calling worker's index (0 .. MaxWorkers - 1), or MaxWorkers
            // on any other thread: the timers' shard of a thread (timer.h)
            SGCL_INLINE_HOT static unsigned worker_index() noexcept {
                return _local ? _index : MaxWorkers;
            }

            // The workers looking for work now (with the credit of the ones
            // woken to look): the reactor's thread gives the seat at its
            // queue up when some do (reactor.h, PollSeat). Sequentially
            // consistent: its look after the seat's release, against a
            // looker's look at the seat after it stops looking
            SGCL_INLINE_HOT unsigned looking() const noexcept {
                return _spinning.load(std::memory_order_seq_cst);
            }

            // The workers of the running start (0: none)
            SGCL_INLINE_HOT unsigned pool() const noexcept {
                return _pool.load(std::memory_order_relaxed);
            }

            // Whether the seat's holder (PollSeat::holder) is a worker asleep
            // in the reactor's queue: the program idle, for the reactor's
            // thread's watch (reactor.h: _watch). Sequentially consistent,
            // after the thread's own store of its watch's end
#if SGCL_REACTOR_IN_WORKERS
            bool holder_asleep_in_queue(uint32_t holder) const noexcept {
                return holder != PollSeat::Free && holder - 1 < pool() && _locals[holder - 1]->in_queue.load(std::memory_order_seq_cst);
            }
#endif

            // The wakes made while the reactor's events are handled, by a
            // worker or by the reactor's thread, for the life of the object
            // (reactor.h: _seat_dispatch, _run). A task the events make
            // ready goes back to the worker that last ran it (the mark in
            // its frame's header, _resume) when that worker is looking for
            // work, through its inbox (_hand_to): its connection's buffers
            // and state are in that core's cache, where a spinning worker
            // that stole it from the global queue spread one connection over
            // the cores (Server-Sent Events 1910 ns at one worker, 3900 to
            // 4400 from two on, measured). Else the worker handling the
            // events keeps the first it is given to run itself (`keep`), and
            // one it ran last itself goes to its next slot (Go's runnext);
            // the rest go where a thread that is no worker puts them, the
            // global queue, where each worker woken or looking takes one
            // (on the worker's own ring a thief takes half, the rest waiting
            // behind the thief's task). A worker's wakes in the scope are
            // a thread's that is no worker (its _local cleared), so that the
            // wakes the events cause in turn (a channel closed for a select,
            // a strand's turn) take the same path
            class DispatchScope {
            public:
                SGCL_INLINE_HOT explicit DispatchScope(Frame* keep) noexcept
                : _saved(std::exchange(_local, nullptr)) {
                    _dispatch_self = _saved;
                    _dispatch_keep = keep;
                    _dispatching = true;
                }

                SGCL_INLINE_HOT ~DispatchScope() {
                    _local = _saved;
                    _dispatching = false;
                    _dispatch_self = nullptr;
                    _dispatch_keep = nullptr;
                }

                DispatchScope(const DispatchScope&) = delete;
                DispatchScope& operator=(const DispatchScope&) = delete;

            private:
                Local* _saved;
            };

            // The queues as they are: for the benchmarks and a look at a load
            struct Statistics {
                unsigned workers = 0;        // the threads of the pool (0: not started)
                size_t global_queued = 0;    // tasks on the global queue
                size_t local_queued = 0;     // tasks on the workers' rings and next slots, together
                unsigned spinning = 0;       // workers looking for work
                unsigned sleeping = 0;       // workers asleep in the kernel
            };

            SGCL_API Statistics statistics();

            // The state, for a hang (debugging)
            SGCL_API void dump(FILE* out) noexcept;

            // The end of a scheduler::stop() (its hold let go of): the timer
            // thread started when the workers run again already, started by
            // another thread during the stop, and a worker of theirs held
            // its timer (timers_held: a worker cannot tell the run being
            // stopped from a new one)
            SGCL_INLINE_HOT void resume_timers_if_running() noexcept {
                if (_running.load(std::memory_order_seq_cst)) {   // seq_cst: against the start's store and a new worker's look at the hold (timer.h: Timers::_start)
                    _resume_timers();
                }
            }

            SGCL_API unsigned workers();

            // The number of workers (0: the hardware concurrency), over the
            // environment and the build's constant. Before the first start
            // it is what the start takes; after it the workers are stopped
            // (stop(): once the ready tasks have run) and started again
            // with the new number, the queues kept, the rings of workers
            // no longer there handed to the global queue (_start)
            SGCL_API void set_workers(unsigned n);

        private:
            friend class WakeBatch;
            friend struct SchedulerRingAccess;   // the tests of the ring (tests/async/scheduler.cpp): its operations on rings of their own

            void _gather(WakeBatch& batch, Frame& frame);   // scheduler.h, below WakeBatch

            // A batch of wakes (WakeBatch) handed over: what as many
            // enqueues to the end of the queues would have left there,
            // with one publication and one wake. On a worker the frames go
            // to the end of the ring together, one look at the thieves'
            // head and one store of the tail for all of them, where every
            // enqueue made both on the line every spinning worker is
            // stealing from (a full ring spills to the global queue, as
            // _push_local's does); from any other thread the global queue
            // takes them as one chain, one exchange on its tail
            // (concurrent::queue: push_range)
            SGCL_API void _enqueue_batch(Frame* frames, unsigned n);

            // The number the next start takes (under _lifecycle): the
            // program's, else the environment's (read once, at the first
            // start), else the build's; 0 the hardware concurrency; at
            // most MaxWorkers
            SGCL_API unsigned _resolve_workers() noexcept;

            // The workers started for frames made ready while they were
            // not running (before the first start, or after a stop): true
            // when they run, and the frames go on as any enqueue's. A start
            // that fails (std::thread's std::system_error, the one throw of
            // a wake) loses no task: the frames go on the global queue,
            // where they wait for the next start, and the error is the
            // waker's, unless the waker is quiet (a QuietWakes scope, a
            // destructor's; or a noexcept call's enqueue), which lets it
            // go: false then. The program ending (runtime_exit): nothing
            // started, false, and the frames dropped, their tasks left
            // where they were. Out of line, after the start, so that the
            // enqueue's own path is what it was
            SGCL_API SGCL_NOINLINE bool _start_for(Frame* frames, unsigned n, bool quiet);

            // After a start of the workers, or at the end of a stop with the
            // workers running again: the timer thread started again when a
            // worker's timer waited for it during a stop
            // (timers_held); refused (std::system_error), the next start
            // tries again
            SGCL_API static void _resume_timers() noexcept;

            // The queues, made once and kept across stops (stop): what was
            // pushed while the workers were away runs at the next start.
            // Under _lifecycle, `made` published when none is there yet:
            // made by the caller before the lock (RULES 3.8)
            SGCL_API void _make_queues(unique_ptr<Global>& made);

            // The workers started. A worker's thread the system refuses
            // (std::thread's std::system_error, thrown to the caller): the
            // workers made before it are joined without having run
            // anything (they wait at the gate until the start is done),
            // and the scheduler is as it was, not running, its queues
            // kept; the next start makes every worker again. False, and
            // nothing touched, once the program is ending (runtime_exit)
            SGCL_API bool _start();

            // The worker that runs a frame, index + 1, above the core's bit
            // (core/coroutine.h: FrameLiveWord): a small number, never an
            // address (the frame is traced conservatively). A load and a
            // store, no read-modify-write: nothing claims the bit of a
            // frame while it is resumed (a running coroutine is held, and
            // destroyed by nobody but itself, later on this thread). Read
            // by a wake from outside the workers (_hand_to_looker,
            // _place_dispatched), which hands the task back to this worker
            // while it looks
            SGCL_INLINE_HOT static void _mark(FrameWord* frame, uint32_t mark) noexcept {
                auto word = frame_live_word(frame);
                word.store(((uintptr_t)mark << 1) | (word.load(std::memory_order_relaxed) & 1), std::memory_order_relaxed);
            }

            // The loop runs a frame: marked, the worker's top while it
            // runs (a transfer from it passes the top on), and the frame a
            // transfer ran let go of when the resume returns
            SGCL_INLINE_HOT static void _resume(Local& local, const Frame& frame) {
                _mark(frame.get(), local.mark);
                local.top = (uintptr_t)frame.get();
                local.depth = 0;
                resume_frame(frame);   // the frame held by the caller's local while the coroutine runs (by reference down from there: a tracked_ptr copied is a barrier and a registration check each)
                local.top = 0;
                if (local.running) {
                    local.running = nullptr;   // a slot of the worker keeps no frame past its run
                }
            }

        public:
            // A transfer of the worker from the frame it runs to another,
            // by a coroutine_handle that `from`'s await_suspend returns
            // (coroutine.h: the co_await of a task nobody started, the end
            // of a task a coroutine awaits): the worker's Local when it
            // may — a worker outside a DispatchScope, whose loop runs
            // `from` at the outermost level (a frame resumed by hand
            // inside it never transfers, or the worker's hold of the frame
            // that resumed it would go), which has made fewer than
            // TransferDepth transfers since its loop last resumed a frame,
            // and whose chain of hand-overs is short of NextChain or has
            // nobody waiting behind it (counted here, as a run of `next`
            // is: at the limit, with a frame on the ring or the global
            // queue, the caller takes the path of the queues, and the loop
            // gives the ring its turn) — else null.
            // The depth is the stack's bound, for every compiler: the
            // library relies on no compiler's lowering of the transfer to
            // a tail call, and one that makes it a call (g++ at -O0) nests one
            // resume frame per transfer until a coroutine suspends to the
            // loop, so a chain of awaits that never suspends would grow the
            // worker's stack without end. At TransferDepth the frame takes
            // the path of the queues instead: into the worker's next slot
            // (no thief reads it; a wake that held it goes to the end of
            // the ring, as at every enqueue to next), and the loop resumes
            // it from its own frame, the depth counted from zero again.
            // The fairness count (chain) is apart: _chain_goes_on restarts
            // it when nothing waits, the depth only the loop's resume does
            SGCL_INLINE_HOT static Local* _transfer_from(FrameWord* from) noexcept {
                Local* l = _local;
                if (l && l->top == (uintptr_t)from && l->depth < TransferDepth && (++l->chain < NextChain || _chain_goes_on(*l))) {
                    return l;
                }
                return nullptr;
            }

            // A chain of hand-overs at its limit (NextChain): the turn it
            // owes the ring and the global queue is given only when one of
            // them holds a frame (false). With nothing there the chain
            // starts its count again and goes on (true): a frame pushed to
            // the end of an empty ring and popped back would only lie there
            // a moment for a looking worker to steal, which in a ping-pong
            // of two tasks moved one of them to another core every few
            // rounds. Two loads of the owner's ring and one of the global
            // queue's head, once per NextChain hand-overs
            SGCL_API static bool _chain_goes_on(Local& l) noexcept;

            // A coroutine whose await_suspend found the awaited task done
            // after await_ready did not (another thread ended it in
            // between) goes on itself: at once, by the handle returned
            // (h), where the worker's loop runs it and the worker's depth
            // allows one more (counted as a transfer: a compiler without
            // the tail call nests a resume frame for it as for any other),
            // else through the queues as the end of a task would have made
            // it ready (the worker's next slot on a worker, the queue of
            // its executor, the global queue from a thread), and nothing
            // is resumed (noop). Rare: a race of a few nanoseconds, so a
            // call, apart from the hot paths
            SGCL_API SGCL_NOINLINE static std::coroutine_handle<> _go_on(std::coroutine_handle<> h, const Frame& frame) noexcept;

            // The worker runs `to` by the transfer: marked, the top, held
            // by the worker (its only holder may have been the word the
            // caller took it from: a detached task's), the thread's
            // current frame; its handle, for await_suspend to return
            SGCL_INLINE_HOT static std::coroutine_handle<> _transfer_to(Local& l, const Frame& to) noexcept {
                _mark(to.get(), l.mark);
                l.top = (uintptr_t)to.get();
                ++l.depth;
                l.running = to;
                current_frame = to.get();
                return handle_of(to.get());
            }

        private:

            // A worker of a start waits until every worker is made (true)
            // or one cannot be (false: it runs nothing and ends), so that
            // no frame is run by a start that may yet fail: a worker of it
            // would enqueue, find the scheduler not running and wait for
            // the lock its starter holds while joining it. Apart from
            // _run, whose loop is the hot one
            SGCL_API SGCL_NOINLINE bool _through_gate() noexcept;

            SGCL_API void _run(unsigned index);

            // A worker that ran out of work and was going to sleep: how it
            // came back (_sleep)
            enum class Woken {
                none,       // by itself: work seen, a stop, or a task of the reactor's queue (not counted as looking)
                credited,   // by a wake, with the credit of a looking worker
                look        // by itself, as a looker (the seat at the reactor's queue kept)
            };

            // The arguments and the result of _sleep, through os::hidden_call (_run)
            struct SleepCall {
                Scheduler* self;
                Local* local;
                Frame* found;
                Woken woken;
            };

#if SGCL_REACTOR_IN_WORKERS
            // Go's limit of the lookers (findrunnable: 2 * nmspinning <
            // gomaxprocs - npidle), at a worker's own start of a look (one
            // woken with the credit always looks): one looker always, more
            // while they are fewer than half the workers awake (running or
            // looking). DESIGN 251 measured it and turned it down while the
            // reactor's thread woke workers: the one that had just finished
            // was refused, the lone looker's window expired, and every
            // event of a ping-pong through the reactor woke a worker
            // through the kernel. With the workers reading the queue a
            // worker refused here sleeps in the queue when the seat is free
            // and runs the event's task itself, one wake as Go's netpoll
            SGCL_INLINE_HOT bool _may_look() const noexcept {
                const unsigned looking = _spinning.load(std::memory_order_relaxed);
                if (looking == 0) {
                    return true;
                }
                const unsigned awake = _active - (unsigned)std::popcount(_sleepers.load(std::memory_order_relaxed));
                return 2 * looking < awake;
            }
#endif

            // A looker, counted with the credit or by itself, stops looking
            // with a task in hand: the count down, the seat at the
            // reactor's queue given up if it is this worker's, and someone
            // still looking if this was the last looker, or the seat given
            // up (_find_work: the same at its end)
            SGCL_API void _leave_with_work() noexcept;

            // The owner's own queues: what a task of the reactor's queue,
            // handled on this worker, put in its next slot or its ring (a
            // channel's wake, a strand's turn)
            SGCL_API Frame _take_own(Local& local) noexcept;

#if SGCL_REACTOR_IN_WORKERS
            // The seat at the reactor's queue: this worker's already, or
            // taken now that it is free (true); never while the queue is
            // closed to the workers
            SGCL_INLINE_HOT bool _seated() noexcept {
                if (!poll_seat.enabled.load(std::memory_order_acquire)) {   // acquire: the reactor's calls, set before it
                    return false;
                }
                const uint32_t me = _index + 1;
                uint32_t h = poll_seat.holder.load(std::memory_order_relaxed);
                if (h == me) {
                    return true;
                }
                return h == PollSeat::Free && poll_seat.holder.compare_exchange_strong(h, me, std::memory_order_acq_rel, std::memory_order_relaxed);
            }

            // The seat given up, when it is this worker's (true): the
            // caller then makes sure someone takes it (_keep_looking, or
            // the reactor's thread asked)
            SGCL_INLINE_HOT bool _unseat() noexcept {
                uint32_t me = _index + 1;
                return poll_seat.holder.load(std::memory_order_relaxed) == me && poll_seat.holder.compare_exchange_strong(me, PollSeat::Free, std::memory_order_seq_cst, std::memory_order_relaxed);
            }
#endif

            // The seat at the reactor's queue free, the queue open to the
            // workers: a look after a fence, against the fence of an
            // unseat's _keep_looking (_find_work's hand-over). Never
            // without the seat (SGCL_REACTOR_IN_WORKERS 0)
            SGCL_INLINE_HOT static bool _seat_free() noexcept {
#if SGCL_REACTOR_IN_WORKERS
                return poll_seat.enabled.load(std::memory_order_acquire) && poll_seat.holder.load(std::memory_order_seq_cst) == PollSeat::Free;
#else
                return false;
#endif
            }

#if SGCL_REACTOR_IN_WORKERS
            // A look at the reactor's queue that does not wait, by the
            // seat's holder between its looks for work: the first task
            // made ready, or one the events put on this worker's own
            // queues, else null
            SGCL_API Frame _poll(Local& mine);

            // A task made ready in a DispatchScope: handed to the worker
            // that last ran it while that worker looks, else kept by the
            // dispatching worker (the first), or put in its next slot when
            // it ran the task last; false: to the queues as any other
            SGCL_API bool _place_dispatched(Frame& frame);
#endif

            // A task made ready on a thread that is no worker: in a
            // DispatchScope as _place_dispatched says, else handed to a
            // worker that looks for work while one does (_hand_to_looker);
            // false: to the global queue, and a sleeper woken when nobody
            // looks (enqueue_on_workers). One relaxed load of the lookers'
            // count when nobody looks
            SGCL_INLINE_HOT bool _placed_off_the_workers(Frame& frame) {
#if SGCL_REACTOR_IN_WORKERS
                if (_dispatching) [[unlikely]] {
                    return _place_dispatched(frame);
                }
#endif
                return _spinning.load(std::memory_order_relaxed) != 0 && _hand_to_looker(frame);
            }

            // The task to a worker's inbox, while it looks (true). Under
            // the inbox's lock, which the owner takes as it stops looking
            // (_inbox_leave): a task is put in only while the owner looks,
            // and the owner takes what is there when it stops, so none is
            // left in an inbox nobody looks at
            SGCL_API static bool _hand_to(Local& l, Frame& frame, bool quiet = false) noexcept;

            // A thread outside the pool (no worker, no dispatch: a job of
            // the blocking pool, the timers' thread, a plain thread) while
            // some worker looks: the task to the inbox of the worker that
            // ran it last, when that worker looks for work (its frame's
            // header names it: _resume), else of another worker that looks
            // (the flags of at most LookerProbes of the workers awake);
            // true when handed. The worker takes it as a hand-over, as a
            // worker's own wake into its next slot is (DESIGN 257): on the
            // core that ran it, if it can, and without the wake of the next
            // sleeper that the last looker leaving with work makes, unless
            // its look after a fence sees work elsewhere (_find_work). A
            // looker refused its look (_may_look) sleeps, so the hand-off to
            // another looker is what keeps a task woken from outside, one
            // after another, from moving between two workers, each hop a
            // wake through the kernel (DESIGN 694, 855). Nothing allocated:
            // a node of the global queue saved
            SGCL_API bool _hand_to_looker(Frame& frame) noexcept;

            static constexpr unsigned LookerProbes = 8;

            // The owner: what its inbox holds, taken (null when empty);
            // `quiet` says it came from _hand_to_looker
            SGCL_API static Frame _inbox_take(Local& l, bool& quiet) noexcept;

            // The owner stops looking: no task handed from here on, and the
            // one handed meanwhile taken
            SGCL_API static Frame _inbox_leave(Local& l, bool& quiet) noexcept;

            SGCL_API static void _inbox_lock(Local& l) noexcept;

            SGCL_INLINE_HOT static void _inbox_unlock(Local& l) noexcept {
                l.inbox_lock.store(0, std::memory_order_release);
            }

            // The owner's push, at the tail; a full ring spills to the
            // global queue
            void _push_local(Local& local, Frame frame) noexcept {
                auto t = local.tail.load(std::memory_order_relaxed);
                auto h = local.head.load(std::memory_order_acquire);
                if (t - h < Local::Size) {
                    _clear_before_push(local, h, t + 1);
                    sgcl::atomic_ref<Frame>(local.slots[t % Local::Size]).store(frame, std::memory_order_release);   // the plain assignment's order (DESIGN 1143)
                    local.tail.store(t + 1, std::memory_order_release);
                } else {
                    _push_global(std::move(frame));
                }
            }

            // The global queue's push: a full ring's spill, a task made ready
            // off the workers that no looking worker took (out of line: the
            // queue's type lies in scheduler.h, DESIGN 1104)
            SGCL_API SGCL_NOINLINE void _push_global(Frame frame) noexcept;

            // The owner's pop, at the head, against the thieves
            SGCL_API static Frame _pop_local(Local& local) noexcept;

            // The owner: the slots taken since the last clear, by the owner
            // or by thieves, nulled, so that a ring holds no frame but the
            // ones queued on it (the word of a slot taken would otherwise
            // hold the frame, and all a finished task's frame still points
            // to, until the ring came round to the slot again: a whole
            // request and its connection in the HTTP server, measured).
            // Only below `head`, as read by the owner (acquire): a thief
            // reads its slots before the exchange that moves the head past
            // them (release), so its reads happen before these stores; a
            // thief whose head is stale may read a slot being nulled, and
            // reads every slot through an atomic_ref's load, under its
            // hazard pointer, so that a frame whose last reference that
            // slot was stays held until the thief's copy holds it, and drops
            // what it read when its exchange fails (DESIGN 1132). Only
            // the owner nulls: a thief's store could land after the ring
            // came round and the owner put a new frame in that slot, which
            // would be lost with the store. The null is an atomic_ref's
            // relaxed store, the code of the tracked_ptr's own assignment
            // (a null store needs no barrier; DESIGN 1143)
            SGCL_API static void _clear_taken(Local& local, uint32_t head) noexcept;

            // The owner, about to fill the slots up to `end` (exclusive):
            // a slot there may be one taken and not yet nulled, whose null
            // would then fall on the new frame, so the taken ones below the
            // head are nulled first when the fill reaches them (end is at
            // most head + Size), and in batches of ClearBatch otherwise
            SGCL_INLINE_HOT static void _clear_before_push(Local& local, uint32_t head, uint32_t end) noexcept {
                if (end - local.cleared > Local::Size || head - local.cleared >= Local::ClearBatch) {
                    _clear_taken(local, head);
                }
            }

            // Half of a victim's ring taken: the first entry returned, the
            // rest moved to this worker's ring. The entries are read, each
            // under this thread's hazard pointer (an atomic_ref's load),
            // then the victim's head exchanged past them; an entry read
            // null (taken and nulled by the owner) or a failed exchange
            // leaves the copies in this ring's free slots, which its tail
            // never reached, and nulls them. The victim's slots taken are
            // the victim's to null (_clear_taken)
            SGCL_API Frame _steal(Local& victim, Local& mine) noexcept;

            // The dead stack below the caller zeroed, never past the floor:
            // the library's setting (SGCL_WORKER_STACK_CLEAR, 4 KB in an
            // optimized build, 64 KB at -O0: src/core/detail/library_settings.h),
            // the frames of a task's last run, with what it called;
            // collector::clear_stack without its query of the pages
            // touched (a call into the system per clear, 150 ns: more than
            // the zeroing), since the task that just ran touched this
            // region, or a page fault maps it once. The blocking pool's
            // threads and the timers' thread clear as much before they
            // park (clear_dead_stack, scheduler.h)
            SGCL_API SGCL_NOINLINE static void _clear_dead_stack(Local& local) noexcept;

            // The lowest address of that clear, below `here` (src/async/scheduler.cpp)
            static uintptr_t _dead_stack_limit(const Local& local, uintptr_t here) noexcept;

            // Nothing of its own: the global queue, then the other
            // workers' rings, from a random one round, for the spin
            // window; this worker counts as looking (spinning) meanwhile,
            // and the one that finds work wakes the next sleeper, so that
            // someone is still looking while work keeps coming.
            // The last looker to leave empty-handed looks once more, after
            // a fence, at every ring and the global queue (Go's
            // findrunnable after it drops nmspinning): a push that saw it
            // still looking woke nobody (_wake_one_if_none_looking), and
            // its last round may have passed that ring before the push, so
            // without the look the frame would wait in a busy worker's
            // ring with every other worker asleep. Either the push's fence
            // comes first, and the look sees the frame, or the looker's
            // does, and the push sees no one looking and wakes a sleeper.
            // Work seen: this worker looks again as a looker (the count up
            // again, a new round), so that a frame taken as the last
            // looker wakes the next sleeper, as any other
            SGCL_API Frame _find_work(Local& mine, bool credited = false) noexcept;

            // Work on the global queue or in another worker's ring: the look
            // of the last looker as it leaves (_find_work) and of a worker
            // about to sleep (_sleep), each after a fence that pairs with
            // the fence of a push (_wake_one_if_none_looking). The rings
            // of the workers whose bit is among the sleepers are skipped,
            // since a sleeper's ring is empty:
            // - only its owner writes to a ring (a push, a batch, the half
            //   of a victim's ring a thief moves into its own ring), and a
            //   worker sets its bit (_sleep) only once its ring is empty
            //   (its pop failed and its look found nothing: a steal fills
            //   the thief's ring only when it returns a frame);
            // - the bit comes off before the worker runs again: the waker
            //   takes it and then stores the park word with release, which
            //   the worker loads with acquire before it runs; a worker that
            //   finds work itself takes its bit before it returns.
            // So a frame the worker pushes after it wakes is ordered after
            // the bit came off, and its push's fence decides: when that
            // fence comes first, this look after its own fence sees the bit
            // gone and the ring's tail with it; when this look's fence
            // comes first, the push sees this looker leaving (_spinning at
            // zero) or its bit among the sleepers, and wakes. A bit read
            // as still set means the worker has not run, so has pushed
            // nothing yet
            SGCL_API bool _work_elsewhere() const noexcept;

            // The credit of a wake whose waker took this worker's bit: its
            // store of the park word follows its exchange on the bit, and a
            // waker preempted between the two leaves this worker waiting for
            // the store; a pause per look, and the core given up to the
            // system after a few hundred (an empty loop burnt the core for
            // the waker's whole time off it: more workers than cores, a
            // sanitizer's stall). Out of line: a cold path of _sleep, which
            // stays small
            SGCL_API SGCL_NOINLINE static void _take_credit(Local& local) noexcept;

            static constexpr unsigned CreditSpins = 256;

            // The sleep: this worker's bit set in the set of sleepers
            // before its last look (against the enqueue that pushes and
            // then looks at the set: one of the two sees the other), then
            // the wait on its own word. The look covers every ring, not
            // only its own: a push into a busy worker's ring that saw
            // nobody looking (the count already down) and no bit of this
            // worker yet woke nobody when no other worker slept, and only
            // this look finds its frame (Go's stopm comes after the P is
            // given back to the idle list and the queues looked at again).
            // Woken::credited when woken by a wake (with the credit), none
            // when it found work itself or the scheduler stops.
            //
            // With the seat at the reactor's queue (SGCL_REACTOR_IN_WORKERS)
            // the wait is in the queue instead of on the word: the kernel
            // ends it for an event of a descriptor, and a wake for it (a
            // sleeper's bit taken, as for any sleeper) is a trigger of the
            // queue's user event (PollSeat::wake_poller), which the waker
            // sends instead of the word's notify when it reads `in_queue`,
            // written before the bit. Back from the queue the bit is taken
            // back (or the wake's credit taken) before the events are
            // handled, since they may put tasks on this worker's ring, which
            // a sleeper's bit says is empty (_work_elsewhere). The first task
            // the events make ready is this worker's to run (`found`): with
            // the credit it stops looking (the caller: _leave_with_work);
            // without, it is not counted as looking, and as Go's findrunnable
            // after its netpoll it gives the seat up and makes sure someone
            // else looks (_keep_looking: a spinner takes the seat, or a
            // sleeper is woken to, or the reactor's thread when every worker
            // is busy). Events that made no task ready for this worker (a
            // thread's wait, a channel, a stale wake): the sleep again.
            // A seat that is free at the look after the bit (its holder gave
            // it up before it could see this bit) is taken by a look instead
            // of a sleep on the word: a sleeper on the word is not woken
            // for a seat (_keep_looking wakes one only when nobody looks,
            // and the reactor's thread when it finds no bit)
            SGCL_API Woken _sleep(Local& local, Frame& found) noexcept;

            // A wake by stop() carries no credit; one by an enqueue does
            SGCL_INLINE_HOT bool _spinning_credit_taken() const noexcept {
                return !_stop.load(std::memory_order_acquire);
            }

            SGCL_INLINE_HOT static bool _has_work(const Local& local) noexcept {
                return local.head.load(std::memory_order_acquire) != local.tail.load(std::memory_order_acquire);
            }

            // One sleeper woken, with the credit of a looking worker, when
            // none is looking: its bit taken out of the set (exactly one
            // waker gets it), the credit counted, its word set
            void _wake_one_if_none_looking() noexcept {
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (_spinning.load(std::memory_order_relaxed) != 0) {
                    return;
                }
                (void)_wake_one();
            }

            // The same for a looker gone with work in hand as the last one
            // (the cascade), or a seat at the reactor's queue given up: when
            // nobody looks and no sleeper is there to wake (every worker
            // busy), and the seat is free, the reactor's thread is told to
            // watch it (reactor.h: _watch): it takes the seat when no worker
            // has read the queue for a while, so that the queue is read while
            // the workers run long tasks or block (a thread's wait on a
            // descriptor, a worker blocked in one), and stays out of the
            // queue while they come back to it between short tasks (Go: the
            // network polled by the scheduler when idle, by sysmon after 10
            // ms). Its fence pairs with a looker's fence after its count
            // goes down, with a sleeper's after its bit (see PollSeat), and
            // with the thread's after the end of its watch
            SGCL_API void _keep_looking() noexcept;

            // One sleeper's bit taken, the credit counted, its wake sent:
            // false when no bit was there. A sleeper asleep in the
            // reactor's queue is woken through the queue, and only when no
            // other sleeps: the others' wake costs as much, and leaves the
            // queue read
            SGCL_API bool _wake_one() noexcept;

            // stop(): every worker woken, without a credit (the one asleep
            // in the reactor's queue through the queue)
            SGCL_API void _wake_all() noexcept;

            // xorshift, a thread's own
            SGCL_API static uint32_t _random() noexcept;

            SGCL_API static thread_local constinit Local* _local;
            SGCL_API static thread_local constinit unsigned _index;
            SGCL_API static thread_local constinit bool _dispatching;        // in a DispatchScope
            SGCL_API static thread_local constinit Local* _dispatch_self;  // its worker (null on the reactor's thread)
            SGCL_API static thread_local constinit Frame* _dispatch_keep;  // where the first task it keeps goes (null: none kept)

            std::vector<unique_ptr<Local>> _locals;
            unique_ptr<Global> _global;
            std::mutex _lifecycle;
            std::atomic<bool> _running = {false};
            std::atomic<uint64_t> _sleepers = {0};
            std::atomic<unsigned> _spinning = {0};
            std::atomic<bool> _stop = {false};
            static constexpr int GateClosed = 0, GateOpen = 1, GateAborted = 2;
            std::atomic<int> _gate = {GateClosed};   // the workers of a start wait at it until the last is made (open) or one cannot be (aborted)
            struct WorkerThread;   // scheduler.h: a std::thread (this header does without <thread>)
            std::vector<WorkerThread> _workers;
            unsigned _active = 0;          // the workers of this start: written before they are made, read by them
            std::atomic<unsigned> _pool = {0};   // the same, for other threads (the reactor's: pool())
            unsigned _workers_asked = 0;   // set_workers (under _lifecycle)
            unsigned _workers_env = 0;     // SGCL_WORKERS, or config::workers
            bool _workers_set = false;
            bool _env_read = false;
        };
        // A frame resumed on this thread (a worker, an executor's thread):
        // the thread's current frame while it runs (coroutine.h:
        // current_frame, for the task-locals of the functions it calls
        // and the tasks it starts), and, for a frame of a strand, the
        // strand told when the run ends. The strand is read before the
        // run and held through it (a tracked_ptr on this stack): the
        // header may say another executor after the run, or nothing, and
        // the coroutine may have destroyed itself
        // (inline: one per frame a worker runs)
        SGCL_INLINE_HOT void resume_frame(const tracked_ptr<FrameWord>& frame) {
            auto running = std::exchange(current_frame, frame.get());
            if (auto q = frame_header(frame.get()).executor.get(); q && q->strand) {
                tracked_ptr<ExecutorQueue> strand(q);
                handle_of(frame.get()).resume();
                current_frame = running;
                strand->run_ended();
            } else {
                handle_of(frame.get()).resume();
                current_frame = running;
            }
        }

        // The definitions of async/coroutine.h's declarations: inline, as the
        // hot paths of a task's start, end and wake (DESIGN 1104: out of line
        // they cost 7 % of an await and of a yield)
        SGCL_INLINE_HOT void enqueue(tracked_ptr<FrameWord> frame, bool next) {
            scheduler_instance().enqueue(std::move(frame), next);
        }

        SGCL_INLINE_HOT void enqueue_quiet(tracked_ptr<FrameWord> frame, bool next) noexcept {
            // rules-lint: ok E4, E7: the quiet form: enqueue<true> hands _start_for quiet = true, which returns false where it would rethrow the refused start, and puts the executor's push in a QuietWakes scope (the walks of E4 and E7 are not path-sensitive; E4 since the starts throw a typed refusal, DESIGN 1500)
            scheduler_instance().enqueue<true>(std::move(frame), next);
        }

        SGCL_INLINE_HOT bool on_worker() noexcept {
            return Scheduler::on_worker();
        }

        SGCL_INLINE_HOT void* transfer_from(FrameWord* from) noexcept {
            return Scheduler::_transfer_from(from);
        }

        SGCL_INLINE_HOT std::coroutine_handle<> transfer_to(void* worker, const tracked_ptr<FrameWord>& to) noexcept {
            return Scheduler::_transfer_to(*static_cast<Scheduler::Local*>(worker), to);
        }

        inline std::coroutine_handle<> go_on(std::coroutine_handle<> h, const tracked_ptr<FrameWord>& frame) noexcept {
            return Scheduler::_go_on(h, frame);
        }
    }
}
