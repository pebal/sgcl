//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/env.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/family.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/park_lock.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <list>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A blocking call from a task: `T r = co_await spawn_blocking(f);`
    // runs f on a pool of threads apart from the scheduler's workers and
    // hands what it returns (or throws) back through a promise
    // (promise.h), the task holding no thread meanwhile; `go_blocking(f);`
    // runs it with no handle, what it throws to on_unhandled. A worker runs
    // every task that is ready; a call that blocks it (a file read
    // without the reactor, getaddrinfo, a C library, a database driver)
    // takes it from all of them for as long as the call lasts, so such a
    // call goes to the blocking pool, whose threads are meant to sit in
    // the kernel: tokio's spawn_blocking, Go's answer being a goroutine
    // whose thread the runtime replaces while it is in the call.
    //
    // The pool, one per process: a queue of jobs and threads that take
    // from it, started with the first job that finds no thread idle and
    // none looking for work, and grown one thread per such job, and one
    // for the jobs a last looker leaves queued as it takes one (below),
    // up to config::blocking_threads (the
    // larger of 64 and four times the hardware concurrency, by default:
    // the threads are expected to block, so there are more of them than
    // cores); a thread that finds the queue empty parks for the idle
    // time (config::blocking_idle_milliseconds, 10 s; blocking_pool::
    // set_idle_time) and exits when nothing came, so that a program that
    // stopped blocking has no threads for it. A job is a managed object
    // holding the closure and the promise: the closure lives there, so
    // that what it captured (a tracked_ptr to the buffer being read into)
    // is traced through the job's pointer map while it runs, and ends
    // with the run, on the pool's thread, before the result is published
    // (DESIGN 1432: a result never points into what it captured by
    // value); the promise is where the task waits. The queue is a list through the jobs' own links in a
    // managed object the pool owns, under a lock held for a link or
    // an unlink (no allocation per job, where a concurrent::queue made a
    // node and read its words under hazard pointers), and a push holds
    // the job while it waits. A thread that has run its jobs
    // looks for more before it parks: one of them at a time spins for the
    // runtime's spin window (scheduler::set_worker_spin, 20 us by
    // default; 0 turns it off), the others park at once. While a thread
    // looks (spinning, or on its way to the look under the lock before it
    // parks) a submit is a push and a count, no lock and no wake through
    // the kernel: Go's spinning M (DESIGN 687). The last looker that
    // takes a job looks at the queue once more and wakes or starts
    // another thread when more is queued, so a job never waits behind one
    // that is busy; a submit that finds no looker takes the pool's mutex,
    // which covers the idle threads, the wake credits and the threads
    // themselves, and wakes an idle thread or starts one. Neither start
    // counts the threads woken and still on their way (a credit not yet
    // taken), so a burst of short jobs, whose submits come faster than a
    // wake through the kernel, grows the pool to its cap (64 jobs at once
    // from a thread, 2026-10-20: 96 threads, about half of the starts
    // from the last lookers, against 16 to 20 before the lookers). A thread that waits
    // for a job with wait() spins the same window on the job's end before
    // it blocks. The round trip of a job that does nothing from a thread
    // is then a few cache lines handed between two cores while the window
    // lasts (0.6 to 1.1 us, 2026-10-20, M2 Ultra under load), two wakes
    // through the kernel (13 to 14 us) after it; each job end costs its
    // thread up to the window of spinning. From a task the job's end wakes
    // the task through its worker's inbox while that worker looks, as the
    // reactor's events do, else through the global queue: the round trip
    // 1.7 to 2.1 us (2026-10-30, load 18), two hand-offs between threads
    // where Go runs the goroutine on the waiter's own thread. A thread of the pool is a
    // thread of the program to the collector, like any other.
    // scheduler::stop() stops the pool too, first, before the timers, the
    // reactor and the workers, which its jobs may wait for;
    // blocking_pool::stop() and wait_idle() are the pool's own.
    namespace detail {
        class BlockingPool;
        SGCL_API BlockingPool& blocking_pool_instance();

        // A job: run by a thread of the pool, once, in two steps: compute()
        // calls the function and keeps what it gives, publish() wakes who
        // waits for it. The pool's thread counts itself among the lookers
        // between the two (BlockingPool::_run_jobs), so that the waiter's
        // next submit, made as soon as it sees the end, finds a looker and
        // starts no thread; run() is both at once, for the other runners
        // (the submitter at the end of the program, the simulation's world)
        struct BlockingJobBase {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(BlockingJobBase) == 24);
                static_assert(alignof(BlockingJobBase) == 8);
                static_assert(offsetof(BlockingJobBase, queue_state) == 8);
                static_assert(offsetof(BlockingJobBase, callable_ended) == 9);
                static_assert(offsetof(BlockingJobBase, next) == 16);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            virtual ~BlockingJobBase() = default;
            virtual void compute() noexcept = 0;
            virtual void publish() noexcept {
            }

            SGCL_INLINE_HOT void run() noexcept {
                compute();
                publish();
            }

            // Under the queue's lock (BlockingPool::Queue): linked and
            // waiting, taken by a thread of the pool, or dropped by its
            // submit, which could start no thread and threw (never run,
            // unlinked by the drop: DESIGN 1500)
            enum : unsigned char { Queued, Taken, Dropped };
            unsigned char queue_state = Queued;

            // compute() ended the callable, on the thread that ran it, after
            // the result's store and before the publish (DESIGN 1432): the
            // job's destructor, run by the sweep, ends only a callable that
            // never ran. Written once, by that thread, before it lets go of
            // the job; in the padding after queue_state
            bool callable_ended = false;

            // The next job of the pool's queue, under its lock; null again
            // once popped
            tracked_ptr<BlockingJobBase> next;
        };

        // A job with its result: the promise the task awaits. Its wake
        // is quiet (QuietWakes): published on a thread of the pool, in a
        // noexcept step, it may find the workers stopped (a job submitted
        // by a task between scheduler::stop()'s stop of the pool and of
        // the workers) and their start refused (std::thread's
        // std::system_error); the woken task is then queued for their next
        // start, as a task's end is, never a throw that ends the program
        template<class T>
        struct BlockingJob : BlockingJobBase {
            void publish() noexcept override {
                if (stored) {
                    QuietWakes quiet;
                    result.publish();
                }
            }

            PromiseState<T> result;   // the state itself, in the job: one object
            bool stored = false;      // compute() claimed the promise and stored in it
        };

        // A job with its closure: what it returns or throws goes to the
        // promise, then the closure ends, then publish() wakes the waiter
        // (DESIGN 1432): what the closure captured lives no longer than the
        // run, and a waiter that sees the end sees the captures gone. The
        // closure is the union's one member, so that the job's destructor
        // ends it only when the run did not (RULES 3.7: an element the owner
        // destroys); its tracked words are traced while it lives and left
        // null by their destructors after
        template<class F, class T>
        struct BlockingJobOf : BlockingJob<T> {
            SGCL_INLINE_HOT explicit BlockingJobOf(F f) noexcept(std::is_nothrow_move_constructible_v<F>)
            : f(std::move(f)) {
            }

            BlockingJobOf(const BlockingJobOf&) = delete;
            BlockingJobOf& operator=(const BlockingJobOf&) = delete;

            ~BlockingJobOf() override {
                if (!this->callable_ended) {
                    // rules-lint: ok E1: the closure is the union's one member, ended by its owner once (RULES 3.7), here only when compute() did not
                    f.~F();   // a job that never ran (dropped by its submit, left queued): its closure ends with it
                }
            }

            void compute() noexcept override {
                try {
                    if constexpr (std::is_void_v<T>) {
                        f();
                        this->stored = this->result.store_value();
                    } else {
                        this->stored = this->result.store_value(f());
                    }
                } catch (...) {
                    this->stored = this->result.store_exception(std::current_exception());
                }
                // rules-lint: ok E1: the closure is the union's one member, ended by its owner once (RULES 3.7), callable_ended set after it
                f.~F();   // the run's end: in the call's own region of this thread, before publish() (a throw from it ends the program: noexcept)
                this->callable_ended = true;
            }

            union {
                F f;
            };
        };

        // A job of go_blocking, with no promise: nobody reads what f
        // gives, so what it returns is dropped and what it throws goes to
        // on_unhandled's handler (coroutine.h), on the thread of the pool
        // that ran it, as a detached task's goes there from the worker
        // that ends it (the default's line names the pool: thread_place)
        // (DESIGN 1432: the closure ends with the run, before the handler
        // hears what it threw, as BlockingJobOf's before its publish)
        template<class F>
        struct BlockingJobDetached : BlockingJobBase {
            SGCL_INLINE_HOT explicit BlockingJobDetached(F f) noexcept(std::is_nothrow_move_constructible_v<F>)
            : f(std::move(f)) {
            }

            BlockingJobDetached(const BlockingJobDetached&) = delete;
            BlockingJobDetached& operator=(const BlockingJobDetached&) = delete;

            ~BlockingJobDetached() override {
                if (!callable_ended) {
                    f.~F();   // a job that never ran: its closure ends with it
                }
            }

            void compute() noexcept override {
                std::exception_ptr error;
                try {
                    (void)f();
                } catch (...) {
                    error = std::current_exception();
                }
                f.~F();   // the run's end, on this thread (noexcept: a throw from it ends the program)
                callable_ended = true;
                if (error) {
                    unhandled_handler.load(std::memory_order_acquire)(error);
                }
            }

            union {
                F f;
            };
        };

        // Asked by the pool before it makes a thread, when set: a test's
        // way to have the start fail as std::thread's does. True refuses
        // the thread, and the start throws the std::system_error a refused
        // thread gives; the hook itself throws nothing (DESIGN 1500).
        // tests/async/blocking.cpp
        SGCL_API extern constinit std::atomic<bool (*)() noexcept> blocking_start_test_hook;

        class BlockingPool {
        public:
            // Made after the scheduler, so destroyed before it (timer.h:
            // Timers), with its queue: the queue is the pool's for its
            // whole life, read by every submitter and pool thread through
            // _queue, which nothing writes after this (RULES 3.5, 3.14)
            SGCL_API BlockingPool();

            // The jobs in their order, linked through their `next`, and the
            // counts of the pool's hand-offs, on one line: a lock held for
            // a link or an unlink and the decisions taken with it, taken by
            // the submitters and the pool's threads only (no managed
            // allocation under it, no destructor takes it: RULES 3.8). Its
            // waiters spin a bounded while and then park (sgcl::detail::ParkLock):
            // past the cap the pool's threads and the submitters together
            // outnumber the cores, and a holder taken off its processor
            // left an exchange loop that only paused burning whole quanta
            // (DESIGN 1120). What the two sides hand each other lies
            // together, so that a round trip moves this line twice and
            // nothing else of the pool's (the job's own lines aside).
            //
            // The lookers: threads that look at the queue under the lock
            // before they park. A thread counts itself in by an increment
            // anywhere and out only under the lock (pop, keep_looking), at
            // the look; a submit reads the count under the lock after its
            // link. So a submit that sees a looker has a look under the
            // lock after its own ahead, which sees the job: it wakes
            // nobody. A thread that takes a job as the last looker while
            // more are queued says so (pop's `more`), and the pool wakes
            // or starts another for them: no job waits behind a busy one
            // (Go's resetspinning).
            struct Queue {
                static constexpr uint64_t Running = uint64_t(1) << 32;   // counts: queued below, running above

                // The job linked; true when a looker will see it
                SGCL_API bool push(const tracked_ptr<BlockingJobBase>& job) noexcept;

                // The first job, unlinked and counted running, or
                // null. `looking`: the caller counts among the lookers, and
                // leaves them with the job it takes; `more`: it was the last
                // looker and jobs stay queued
                SGCL_API tracked_ptr<BlockingJobBase> pop(bool& looking, bool& more) noexcept;

                // A looker's look before it parks: true (still a looker)
                // when a job is queued, else it leaves the lookers
                SGCL_API bool keep_looking() noexcept;

                // The job dropped by its submit (BlockingPool::_start):
                // unlinked, out of the counts and never run by the pool;
                // false when a thread took it already (it runs there)
                SGCL_API bool drop(BlockingJobBase& job) noexcept;

                SGCL_INLINE_HOT void look() noexcept {
                    looking.fetch_add(1, std::memory_order_relaxed);
                }

                // A job ran: true when nothing is queued or running any more
                SGCL_INLINE_HOT bool end() noexcept {
                    return counts.fetch_sub(Running, std::memory_order_seq_cst) == Running;
                }

                // Whether a job is queued, read without the lock (the spin,
                // a pop's quick look): a hint, the look under the lock decides
                SGCL_INLINE_HOT bool empty() const noexcept {
                    return uint32_t(counts.load(std::memory_order_acquire)) == 0;
                }

                SGCL_INLINE_HOT size_t queued() const noexcept {
                    return uint32_t(counts.load(std::memory_order_relaxed));
                }

                // Queued or running
                SGCL_INLINE_HOT size_t pending() const noexcept {
                    const uint64_t c = counts.load(std::memory_order_seq_cst);
                    return size_t(uint32_t(c)) + size_t(c >> 32);
                }

                tracked_ptr<BlockingJobBase> head;   // under lock
                tracked_ptr<BlockingJobBase> tail;   // under lock
                // Queued (bits 0..31) and running (32..63), changed under the
                // lock but for end() and a drop: what pending() reads at once.
                // 2^32 jobs queued would take more memory than a machine has
                std::atomic<uint64_t> counts = {0};
                std::atomic<unsigned> looking = {0};
                sgcl::detail::ParkLock lock;
            };

            struct Statistics {
                unsigned threads = 0;   // the threads of the pool now (0: none, or not started)
                unsigned idle = 0;      // of them, parked with nothing to do
                size_t queued = 0;      // jobs waiting for a thread
            };

            SGCL_INLINE_HOT ~BlockingPool() {
                stop();
            }

            // The job queued, and a thread woken for it or started unless
            // a looker will see it (Queue); the push is outside the pool's
            // lock, under the queue's. With no looker the decision is under
            // the pool's lock, so that a thread about to park (which leaves
            // the lookers under it) is seen here as idle and woken. Once
            // the program is ending (scheduler.h: runtime_exit) no thread
            // of the pool runs: a job submitted from a task is never run,
            // and the task waiting for it stays parked, as a task parked at
            // exit does; one from any other thread runs on that thread,
            // rather than never
            SGCL_API void submit(const tracked_ptr<BlockingJobBase>& job);

            // Every thread woken to drain the queue and exit, then joined;
            // a job queued meanwhile is run before the last thread goes
            // (the next submit starts the pool again)
            SGCL_API void stop();

            // Blocks until every job queued so far has run: counted among
            // the waiters before the look at the counts, which the thread
            // that ends the last job reads after its decrement (both
            // sequentially consistent), so that one of the two sees the
            // other; the notify is under the lock
            SGCL_API void wait_idle();

            // The jobs queued or running
            SGCL_INLINE_HOT size_t pending() noexcept {
                return _queue->pending();
            }

            SGCL_API Statistics statistics();

            SGCL_INLINE_HOT void set_idle_time(duration d) {
                std::lock_guard lock(_m);
                _idle_time = d;
            }

            SGCL_INLINE_HOT duration idle_time() {
                std::lock_guard lock(_m);
                return _idle_time;
            }

            // The most threads the pool grows to: set_threads', else
            // SGCL_BLOCKING_THREADS (read once, at the first need), else
            // config::blocking_threads; 0 in any of them the larger of 64
            // and four times the hardware concurrency. A smaller number
            // stops the growth at once; the threads over it exit as they
            // run out of work (the idle time)
            SGCL_INLINE_HOT unsigned cap() {
                std::lock_guard lock(_m);
                return _cap();
            }

            SGCL_INLINE_HOT void set_cap(unsigned n) {
                std::lock_guard lock(_m);
                _cap_set = true;
                _cap_asked = n;
            }

        private:
            using Threads = std::list<std::thread>;

            // Under _m
            SGCL_INLINE_HOT unsigned _cap() noexcept {
                if (!_cap_set && !_cap_env_read) {
                    _cap_env_read = true;
                    _cap_asked = env_unsigned("SGCL_BLOCKING_THREADS", config::blocking_threads);
                }
                return _cap_asked ? _cap_asked : std::max(64u, 4 * std::thread::hardware_concurrency());
            }

            // A thread started for the job, under the lock: the handles of
            // the threads that exited on their own are joined after (they
            // are done). A thread that cannot be started (std::thread's
            // std::system_error) leaves no entry, which stop() would wait
            // for and the cap would count. With another thread there the
            // job waits for it in the queue, as at the cap: every thread
            // looks at the queue before it parks or leaves, and none is
            // idle (a submit with one idle wakes it and starts nothing).
            // With none the job could only wait for the next submit: it is
            // dropped instead, owed to nobody (out of the queue's counts),
            // and the throw is its submitter's, so a spawn_blocking that
            // throws never runs its function. Once the program is ending
            // (scheduler.h: runtime_exit) no thread is started: the job is
            // dropped as that one, and run on its submitter when that is no
            // worker. A null job: a thread started for the jobs a last
            // looker left queued (_wake_for_more), whose failure throws
            // nothing and drops nothing, the looker coming back to the
            // queue after its job
            SGCL_API void _start(std::unique_lock<std::mutex>& lock, const tracked_ptr<BlockingJobBase>& job);

            // A thread of the pool: jobs while there are any, then a look
            // for more (a spin of the runtime's window for one thread at a
            // time), then parked for the idle time; woken with a credit (a
            // job came) it looks again, woken without (a stop) it drains
            // and exits, timed out it exits. Its look before the park is
            // under the pool's lock and the queue's (keep_looking): a
            // submit that saw it looking is behind the queue's lock, one
            // that did not is behind the pool's and sees it idle.
            SGCL_API void _run(Threads::iterator it);

            // The jobs queued, run while there are any. A frame of its own
            // below _run's, so that everything of a job — its pointer and
            // the temporaries of the call, which an unoptimized build keeps
            // in the frame and not in a register — is in the dead stack
            // clear_dead_stack zeroes, not in _run's live frame. `looking`:
            // whether the thread counts among the queue's lookers, left with
            // the first job it takes and taken again after each one it ran,
            // before the job's end is published (it will look at the queue
            // again before it parks, and the waiter's next submit, made as
            // soon as it sees the end, finds it a looker)
            SGCL_API SGCL_NOINLINE void _run_jobs(Queue& queue, bool& looking) noexcept;

            // A thread for the jobs a last looker left queued as it took
            // one: an idle one woken, or one started
            SGCL_API void _wake_for_more() noexcept;

            // The job its submit gives up (_start), under _m: out of the
            // queue's counts, wait_idle's waiters told when nothing is left;
            // false when a thread of the pool took it already (it runs there)
            SGCL_API bool _drop(BlockingJobBase& job) noexcept;

            // The spin of one thread at a time for the runtime's window
            // (spin_until), on the queue's count: true when a job came
            SGCL_API bool _spin(const Queue& queue) noexcept;

            // The thread's exit, under the lock its decision was taken
            // under: its handle to the finished list, to be joined by a
            // start or a stop (a thread cannot join itself). One lock for
            // the decision and the leave, so that a submit between the two
            // never counts a thread that is neither idle nor going to look
            // at the queue again (it would neither wake nor start one, and
            // the job would wait for the next submit)
            SGCL_INLINE_HOT void _leave(Threads::iterator it) noexcept {
                _finished.splice(_finished.end(), _threads, it);
                if (_threads.empty()) {
                    _exit_cv.notify_all();
                }
            }

            std::mutex _m;
            std::condition_variable _cv;        // the parked threads
            std::condition_variable _exit_cv;   // stop(): the last thread gone
            std::condition_variable _idle_cv;   // wait_idle(): nothing queued, nothing running
            Threads _threads;                   // the threads alive, guarded by _m
            Threads _finished;                  // exited, not yet joined
            unsigned _idle = 0;                 // threads parked and not yet credited with a job
            unsigned _notify = 0;               // credits handed out and not yet taken
            bool _stop = false;
            duration _idle_time = std::chrono::milliseconds(config::blocking_idle_milliseconds);
            unsigned _cap_asked = 0;         // set_cap, or SGCL_BLOCKING_THREADS, or config::blocking_threads (under _m)
            bool _cap_set = false;
            bool _cap_env_read = false;
            // Read-mostly, on a line of its own (RULES §6): the queue, made
            // by the constructor and never written after it, read by every
            // submit without _m; wait_idle's waiters, read by the end of a
            // job that empties the pool, written rarely
            alignas(config::cache_line_size) unique_ptr<Queue> _queue;
            std::atomic<unsigned> _idle_waiters = {0};
            // The one spinning thread's seat, on a line of its own (RULES
            // §6): written by the pool's threads at their looks, read
            // before the exchange so that a taken seat costs a load
            alignas(config::cache_line_size) std::atomic<bool> _spinner = {false};
            [[maybe_unused]] unsigned char _spinner_pad[config::cache_line_size - sizeof(std::atomic<bool>)] = {};
        };

        // The singleton: its destruction at exit ends the runtime first
        // (scheduler.h: runtime_exit)
        SGCL_API BlockingPool& blocking_pool_instance();

        // A thread's wait for a job: the runtime's spin window
        // (spin_until) on the job's end, four pauses at most between two
        // looks (blocking.cpp: SpinPausesMax), before the promise's wait
        // blocks in the kernel; nothing once it ended
        SGCL_API SGCL_NOINLINE void spin_until_done(const PromiseBase& p) noexcept;

        SGCL_INLINE_HOT void spin_for_done(const PromiseBase& p) noexcept {
            if (!p.done()) {
                spin_until_done(p);
            }
        }
    }

    // The handle of a job on the pool: `co_await` gives what f returned,
    // or rethrows what it threw, and so does wait() for a thread; the job
    // runs whether or not the handle is kept (a handle dropped is a job
    // whose result nobody reads, and the job is the collector's once it
    // ran). A tracked_ptr to the job: the handle holds a tracked word and
    // lives where one may (a stack, a task's frame, a managed object, a
    // sgcl::vector of handles), in a box elsewhere (DESIGN 639, 645);
    // move-only, and a handle moved from holds no job.
    template<class T>
    class blocking_task {
    public:
        using families = sgcl::families<family::completion>;

        using value_type = T;

        blocking_task() noexcept = default;

        // The job taken over, the source left empty (a move of a
        // tracked_ptr is a copy: the source's word is reset by hand)
        blocking_task(blocking_task&& o) noexcept
        : _job(o._job) {
            o._job.reset();
        }

        blocking_task& operator=(blocking_task&& o) noexcept {
            if (this != &o) {
                _job = o._job;
                o._job.reset();
            }
            return *this;
        }

        blocking_task(const blocking_task&) = delete;
        blocking_task& operator=(const blocking_task&) = delete;

        SGCL_INLINE_HOT bool done() const noexcept {
            return _job && _job->result.done();
        }

        // Waits for the job, on this thread: what f returned, or what it
        // threw, rethrown. Not from a task on a worker. The thread spins
        // the runtime's window on the job's end first (detail::
        // spin_for_done), then blocks in the kernel
        SGCL_INLINE_HOT T wait() {
            assert(!detail::on_worker() && "wait() blocks the worker: co_await the job from a task");
            detail::spin_for_done(_job->result);
            if constexpr (std::is_void_v<T>) {
                _job->result.wait();
            } else {
                return std::move(_job->result.wait());
            }
        }

        // `co_await spawn_blocking(f)`: the task suspended until the job ran
        class awaiter {
        public:
            SGCL_INLINE_HOT bool await_ready() {
                return _aw.await_ready();
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                return _aw.await_suspend(h);
            }

            SGCL_INLINE_HOT T await_resume() {
                if constexpr (std::is_void_v<T>) {
                    _aw.await_resume();
                } else {
                    return std::move(_aw.await_resume());
                }
            }

        private:
            friend class blocking_task;

            SGCL_INLINE_HOT explicit awaiter(const tracked_ptr<detail::BlockingJob<T>>& job) noexcept
            : _job(job)
            , _aw(_job->result.operator co_await()) {
            }

            tracked_ptr<detail::BlockingJob<T>> _job;   // held here too: the awaiter outlives the handle it came from
            typename detail::PromiseState<T>::awaiter _aw;
        };

        SGCL_INLINE_HOT awaiter operator co_await() noexcept {
            return awaiter(_job);
        }

        // What f returned, or what it threw, as a task's result() has it:
        // waited for first, on this thread, when the job has not run yet;
        // a reference into the job (void for a job of nothing)
        SGCL_INLINE_HOT decltype(auto) result() {
            detail::spin_for_done(_job->result);
            return _job->result.result();
        }

        // A case of a select: f() once the job ran
        template<class F>
        SGCL_INLINE_HOT auto on_done(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _job->result.on_done(std::move(f));
        }

    private:
        template<class F>
        friend auto spawn_blocking(F f);

        // From the job, by spawn_blocking
        SGCL_INLINE_HOT explicit blocking_task(const tracked_ptr<detail::BlockingJob<T>>& job) noexcept
        : _job(job) {
        }

        tracked_ptr<detail::BlockingJob<T>> _job;   // a tracked word: the handle on a stack, in a frame or a managed object, in a box elsewhere (DESIGN 645)
    };

    // f queued for the pool: `T r = co_await sgcl::async::spawn_blocking(f);`
    // from a task, `spawn_blocking(f).wait()` from a thread. f is moved
    // into the job, a managed object, so it may capture tracked pointers;
    // it ends when its run ends, before the result is published, so the
    // result never points into what it captured by value (T is decayed: a
    // reference f returns is copied); what it captures by reference must
    // outlive the job, which a task's locals do while the task awaits it
    template<class F>
    SGCL_INLINE_HOT auto spawn_blocking(F f) {
        using T = std::decay_t<std::invoke_result_t<F&>>;
        tracked_ptr<detail::BlockingJobOf<F, T>> job = make_tracked<detail::BlockingJobOf<F, T>>(std::move(f));
        job->result.link();   // the promise's channel, before the job is given to the pool (ChannelState::link)
        detail::blocking_pool_instance().submit(job);
        return blocking_task<T>(job);
    }

    // f queued for the pool and let go of, go()'s counterpart for a
    // blocking call: `sgcl::async::go_blocking(f);` runs f on a thread of
    // the pool, keeps no handle, drops what f returns, and gives what f
    // throws to on_unhandled's handler, which a dropped handle of
    // spawn_blocking would leave in a promise nobody reads. The same job
    // and the same pool as spawn_blocking's, so the same rules: f may
    // capture tracked pointers, and what it captures by reference must
    // outlive the job; the call throws as spawn_blocking's does
    template<class F>
    SGCL_INLINE_HOT void go_blocking(F f) {
        tracked_ptr<detail::BlockingJobDetached<F>> job = make_tracked<detail::BlockingJobDetached<F>>(std::move(f));
        detail::blocking_pool_instance().submit(job);
    }

    // The pool as the program sees it
    struct blocking_pool {
        using statistics = detail::BlockingPool::Statistics;

        // The threads, the idle ones among them, the jobs waiting
        SGCL_INLINE_HOT static statistics get_statistics() {
            if (detail::runtime_exiting()) {
                return {};   // the end of the program: the pool joined, perhaps destroyed (scheduler.h: runtime_exit)
            }
            return detail::blocking_pool_instance().statistics();
        }

        // The most threads the pool grows to: set_threads', else
        // SGCL_BLOCKING_THREADS from the environment (read once), else
        // config::blocking_threads; 0 in any of them the larger of 64 and
        // four times the hardware concurrency
        SGCL_INLINE_HOT static unsigned max_threads() {
            if (detail::runtime_exiting()) {
                return 0;
            }
            return detail::blocking_pool_instance().cap();
        }

        // The most threads from now on (0: the default above). A smaller
        // number stops the growth at once; threads over it exit as they
        // run out of work, after the idle time
        SGCL_INLINE_HOT static void set_threads(unsigned n) {
            if (detail::runtime_exiting()) {
                return;
            }
            detail::blocking_pool_instance().set_cap(n);
        }

        // How long an idle thread waits for a job before it exits
        // (config::blocking_idle_milliseconds by default)
        SGCL_INLINE_HOT static void set_idle_time(duration d) {
            if (detail::runtime_exiting()) {
                return;
            }
            detail::blocking_pool_instance().set_idle_time(d);
        }

        SGCL_INLINE_HOT static duration idle_time() {
            if (detail::runtime_exiting()) {
                return duration::zero();
            }
            return detail::blocking_pool_instance().idle_time();
        }

        // Blocks until every job queued so far has run
        SGCL_INLINE_HOT static void wait_idle() {
            assert(!detail::on_worker() && "wait_idle() blocks the worker");
            if (detail::runtime_exiting()) {
                return;   // nothing queued runs any more, and a job submitted now runs on its submitter
            }
            detail::blocking_pool_instance().wait_idle();
        }

        // The jobs queued run to the end and the threads joined: for a
        // program that wants its threads gone at a point of its own (the
        // end of the program, and scheduler::stop(), do it); the next
        // spawn_blocking starts the pool again. It waits for a job in a
        // call that waits on another party (a terminal's read, a FIFO's on
        // macOS: io/file.h) until that call returns; the end of the program
        // does not: when every thread left is in such a call it lets them
        // go, and a job still queued then never runs (DESIGN 911)
        SGCL_INLINE_HOT static void stop() {
            assert(!detail::on_worker() && "stop() blocks the worker");
            if (detail::runtime_exiting()) {
                return;   // stopped by the end of the program already
            }
            detail::blocking_pool_instance().stop();
        }
    };
}
