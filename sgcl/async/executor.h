//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/req.h>   // detail::OneOf
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/family.h>
#include <sgcl/async/mixin/task_queue.h>
#include <sgcl/async/scheduler.h>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    class strand;

    // A task on a thread of the program's choosing. The scheduler runs a
    // task on whichever worker is free; a platform's UI toolkit (Cocoa,
    // Win32, GTK, the browser) and many a C library demand one thread,
    // usually the main one, for every call into them. An executor is a
    // queue of frames that only the thread running the executor resumes:
    // `ex.run()` is that thread's loop, run(task) the loop until the task
    // is done (`int main() { sgcl::async::executor main; return main.run(program()); }`:
    // the program one task on the main thread), poll() one pass over
    // what is queued, for a foreign loop (a CFRunLoop, a GMainLoop, a
    // game's frame) that calls it when it has a moment. A task moves to
    // an executor with `co_await sgcl::async::on(ex)` (Kotlin's
    // withContext(Dispatchers.Main)) and back to the pool with `co_await
    // sgcl::async::on_workers()`; ex.spawn(t) starts a task on it. A task on an
    // executor stays on it: its frame remembers the executor (coroutine.h:
    // FrameHeader), and every wake of the frame, whatever woke it (a
    // channel, a timer, a task it awaited, a yield, a select), goes
    // through the scheduler's enqueue, which routes it to the executor's
    // queue (scheduler.h: ExecutorQueue). A task the task awaits runs
    // where the task does, as a call would; a task it spawns with
    // sgcl::async::spawn or go runs on the pool, a task it spawns with ex.spawn
    // on ex.
    //
    // The thread running the executor parks when the queue is empty, on
    // the queue's own word, and a push wakes it (after the spin every
    // worker does before it sleeps); stop() makes run() return after the
    // frame it is resuming, from any thread. What stop() stops is the
    // loop, not the tasks: they stay on the queue, suspended, and the next
    // run() or poll() resumes them; a stop() with no run in progress makes
    // the next run() return at once. An executor destroyed leaves its
    // tasks the same way, suspended for good: the queue is a managed
    // object every frame on it holds through its header, so nothing
    // dangles, a wake of such a task lands on the queue nobody runs, and
    // the frames are the collector's when nothing else holds them, their
    // destructors never run, as with a task the scheduler was stopped
    // under. A program that wants its tasks finished lets them finish, or
    // runs the executor until they are.
    //
    // The queue is held by a tracked_ptr: the executor holds a tracked word
    // and lives where one may (a stack, a coroutine's frame, a managed
    // object), so that an executor kept in a frame or an object its queue
    // reaches back to is collected with it; in unmanaged memory (a global,
    // a std container) it is kept in a box (DESIGN 639, 645).
    class executor
    : public mixin::task_queue<executor> {
    public:
        using families = sgcl::families<family::task_queue>;

        SGCL_INLINE_HOT executor() noexcept
        : _q(make_tracked<detail::ExecutorQueue>(false)) {
        }

        executor(const executor&) = delete;
        executor& operator=(const executor&) = delete;

        // The calling thread's loop: what is queued, run; nothing queued,
        // parked; until stop()
        // noexcept, as run_until and poll: an executor's own frames are
        // resumed (resume_frame), and nothing leaves a task's resume but
        // into its promise; the queue's pop and take cannot throw
        SGCL_INLINE_HOT void run() noexcept {
            assert(!detail::on_worker() && "run() blocks the worker: run an executor on a thread of its own");
            _loop([] { return false; });
        }

        // The loop until the task is done (or stop()): the task started
        // on this executor when nobody started it yet, waited for through
        // a task of this executor that awaits its end (one awaiter per
        // task: nobody else co_awaits it meanwhile; the result stays for
        // t.result()). The loop runs until the watcher is done, which is
        // right after t: the watcher is resumed here, whatever thread t
        // ended on, so the end of t is a wake of this loop
        template<class T>
        void run_until(task<T>& t) noexcept {
            assert(!detail::on_worker() && "run_until(t) blocks the worker: co_await t from a task");
            if (t.done()) {
                return;
            }
            if (_watched != &t || _watcher.done()) {   // a watcher left by a stop is taken up again for the same task: a second awaiter of t would take the first's place and leave it with no frame to resume (coroutine.h: await)
                if (!_watcher.done()) {
                    _watcher.detach();   // the watcher of another task, left by a stop: it runs on to that task's end (DESIGN 302), never destroyed while it waits
                }
                // rules-lint: ok a spawn on this executor: a push on its queue, which starts no worker and cannot throw; E7: so neither ExecutorQueue::_dispatch (a strand's) nor Scheduler::_start_for, which its join names, is reached
                _watcher = spawn(_watch(t));
                _watched = &t;
            }
            _loop([&] { return _watcher.done(); });
            if (_watcher.done()) {
                _watcher = task<>();
                _watched = nullptr;
            }
        }

        // The loop until the task is done, and its result (or what it
        // threw): the main function's idiom, `return main.run(program());`
        template<class T>
        SGCL_INLINE_HOT T run(task<T> t) {
            run_until(t);
            assert(t.done() && "the executor was stopped before the task ended");
            return std::move(t.result());
        }

        SGCL_INLINE_HOT void run(task<> t) {
            run_until(t);
            assert(t.done() && "the executor was stopped before the task ended");
            t.result();
        }

        // One pass, on the calling thread: the frames queued at the call
        // run (each to its next suspension; one queued by them meanwhile
        // waits for the next pass), and their number returned; nothing
        // queued, nothing done. For a loop of the program's own
        SGCL_API size_t poll() noexcept;

        // run() returns, after the frame it is resuming; from any thread
        // (a task on the executor, a signal handler's thread, the program's
        // last line). The tasks stay queued for the next run() or poll()
        SGCL_INLINE_HOT void stop() noexcept {
            _q->stop();
        }

        // Whether a run() or a poll() is in progress
        SGCL_INLINE_HOT bool running() const noexcept {
            return _q->running.load(std::memory_order_acquire);
        }

        // A task started on this executor: queued here, run by the thread
        // that runs the executor; nodiscard as sgcl::async::spawn (a task
        // object dropped lets the task run on unread; go() for a task
        // nobody waits for)
        template<class T>
        [[nodiscard]] SGCL_INLINE_HOT task<T> spawn(task<T> t) {
            [[maybe_unused]] bool first = t._start(_q);
            assert(first && "a task is spawned once");
            return t;
        }

        // go(t), and spawn(f) and go(f) of a coroutine function with
        // captures (sgcl::async::spawn): the provider's, over this spawn
        using task_queue::spawn;

    private:
        friend class on;

        template<class Done>
        void _loop(Done done) noexcept {
            [[maybe_unused]] bool was = _q->running.exchange(true, std::memory_order_acq_rel);
            assert(!was && "an executor is run by one thread at a time");
            for (;;) {
                if (_q->stopping.load(std::memory_order_acquire) && _q->stopping.exchange(false, std::memory_order_acq_rel)) {
                    break;
                }
                if (done()) {
                    break;
                }
                if (auto f = _q->pop()) {
                    // rules-lint: ok E7: resume_frame rethrows only through a strand's run_ended, and a frame popped from an executor's own queue carries that executor, never a strand
                    detail::resume_frame(std::move(f));
                }
            }
            _q->running.store(false, std::memory_order_release);
        }

        // The wait of the watcher: the task's end, its result and its
        // exception left where they are (`co_await t` would move the
        // result out)
        template<class T>
        struct done_awaiter {
            task<T>& t;

            SGCL_INLINE_HOT bool await_ready() const noexcept {
                return t.done();
            }

            // noexcept, unlike a task's awaiter: the watcher runs on this
            // executor (spawn set its header), so a start of t here is a
            // push on the executor's queue, which starts no worker and
            // cannot throw
            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) noexcept {
                auto frame = detail::frame_of(h);
                // rules-lint: ok a start on the awaiting frame's executor (the comment above): no worker started; E7: so neither ExecutorQueue::_dispatch (a strand's) nor Scheduler::_start_for, which its join names, is reached
                t._start(detail::frame_header(frame.get()).executor);   // not started yet: here
                return t._promise().await(h, std::move(frame));
            }

            SGCL_INLINE_HOT void await_resume() const noexcept {
            }
        };

        // The task of run_until: a task on this executor that awaits t's
        // end. It touches t only until it suspends: a watcher left behind
        // by a stop wakes later with a reference that may be gone
        template<class T>
        static task<> _watch(task<T>& t) {
            co_await done_awaiter<T>{t};
        }

        tracked_ptr<detail::ExecutorQueue> _q;   // a tracked word: the executor on a stack, in a frame or a managed object, in a box elsewhere (DESIGN 645)
        task<> _watcher;             // the watcher of run_until, kept across a stop for the same task
        const void* _watched = nullptr;
    };

    // An executor with no thread of its own: its tasks run on the workers,
    // never two at once, in the order they were queued (Boost.Asio's
    // strand): serial access to something without a lock, the handler of
    // a connection, the owner of a document. A task on a strand that waits
    // leaves the strand to the next task, and comes back through the
    // strand's queue when it is woken, so the strand is held between two
    // suspensions of a task and never across one: a task that reads a
    // structure, awaits, and writes it does not find it as it left it
    // (a mutex does that, mutex.h). `co_await sgcl::async::on(s)` moves a task to
    // the strand, s.spawn(t) starts one there; the frame remembers the
    // strand as it would an executor. The head of the queue is handed to
    // the workers when the strand goes from idle to busy, the next one
    // when the running task suspends or finishes (scheduler.h:
    // ExecutorQueue, resume_frame): a strand costs its queue and one
    // count, and nothing while nothing is queued.
    class strand
    : public mixin::task_queue<strand> {
    public:
        using families = sgcl::families<family::task_queue>;

        SGCL_INLINE_HOT strand() noexcept
        : _q(make_tracked<detail::ExecutorQueue>(true)) {
        }

        strand(const strand&) = delete;
        strand& operator=(const strand&) = delete;

        // A task started on this strand: queued here, run by a worker in
        // its turn
        template<class T>
        [[nodiscard]] SGCL_INLINE_HOT task<T> spawn(task<T> t) {
            [[maybe_unused]] bool first = t._start(_q);
            assert(first && "a task is spawned once");
            return t;
        }

        // go(t), and spawn(f) and go(f) of a coroutine function with
        // captures (sgcl::async::spawn): the provider's, over this spawn
        using task_queue::spawn;

        // Whether a task of the strand runs or is queued at this moment
        SGCL_INLINE_HOT bool busy() const noexcept {
            return _q->pending.load(std::memory_order_acquire) != 0;
        }

    private:
        friend class on;

        tracked_ptr<detail::ExecutorQueue> _q;   // a tracked word, as the executor's (DESIGN 645)
    };

    // `co_await sgcl::async::on(ex)`: the task goes on on the executor (or the
    // strand), from the next line; at once when it is there already. What
    // it awaits from then on wakes it there. From a thread that is no
    // worker and no executor (a task resumed by hand) as from a worker
    class [[nodiscard]] on {
    public:
        // The executor or the strand, by reference: a temporary would be a
        // queue nobody runs, the task suspended there for good. The
        // library's two queues alone (a closed list, MIXINS 4): the frame
        // goes onto the queue's own ExecutorQueue, which no contract names,
        // so a queue of the program's is refused at the call
        template<class Q>
            requires req::declares<Q, family::task_queue> && sgcl::detail::OneOf<std::remove_const_t<Q>, executor, strand>
        SGCL_INLINE_HOT explicit on(Q& q) noexcept
        : _q(q._q) {
        }

        // A temporary refused, a const one too (Q& above would take it as
        // const Q&)
        template<class Q>
            requires req::declares<Q, family::task_queue> && sgcl::detail::OneOf<std::remove_const_t<Q>, executor, strand>
        on(const Q&&) = delete;

        SGCL_INLINE_HOT bool await_ready() const noexcept {
            return false;
        }

        // The frame's executor set, the frame queued there: from the push
        // on the executor's thread may run it, so nothing of the frame is
        // touched past it
        template<class P>
        bool await_suspend(std::coroutine_handle<P> h) {
            auto frame = detail::frame_of(h);
            auto& header = detail::frame_header(frame.get());
            if (header.executor.get() == _q.get()) {
                return false;   // there already
            }
            header.executor = _q;
            _q->push(std::move(frame), false);
            return true;
        }

        SGCL_INLINE_HOT void await_resume() const noexcept {
        }

    private:
        tracked_ptr<detail::ExecutorQueue> _q;
    };

    // `co_await sgcl::async::on_workers()`: the task goes on on the pool of
    // workers, from the next line; at once when it is on a worker with no
    // executor. A task that left the main thread for a computation
    struct [[nodiscard]] on_workers {
        SGCL_INLINE_HOT bool await_ready() const noexcept {
            return false;
        }

        template<class P>
        bool await_suspend(std::coroutine_handle<P> h) {
            auto frame = detail::frame_of(h);
            auto& header = detail::frame_header(frame.get());
            if (!header.executor && detail::on_worker()) {
                return false;
            }
            header.executor = nullptr;
            detail::enqueue(std::move(frame), false);
            return true;
        }

        SGCL_INLINE_HOT void await_resume() const noexcept {
        }
    };

    // The task started on the executor or the strand, for
    // `auto t = spawn(f(), ex);` and `go(f(), ex);`: any queue of tasks
    // (family::task_queue), the program's included, by reference and not
    // const, as the queue's own spawn is (a const queue refused at the
    // call). The queue's own go(t), spawn(f) and go(f) run where it has
    // them (mixin::task_queue's, or its own); a queue with the contract
    // alone gets the same over its spawn(t)
    template<class T, class Q>
        requires req::declares<Q, family::task_queue> && (!std::is_const_v<Q>)
    [[nodiscard]] SGCL_INLINE_HOT task<T> spawn(task<T> t, Q& q) {
        return q.spawn(std::move(t));
    }

    template<class T, class Q>
        requires req::declares<Q, family::task_queue> && (!std::is_const_v<Q>)
    SGCL_INLINE_HOT void go(task<T> t, Q& q) {
        if constexpr (requires { q.go(std::move(t)); }) {
            q.go(std::move(t));
        } else {
            q.spawn(std::move(t)).detach();
        }
    }

    template<detail::TaskFactory F, class Q>
        requires req::declares<Q, family::task_queue> && (!std::is_const_v<Q>)
    [[nodiscard]] SGCL_INLINE_HOT auto spawn(F f, Q& q) {
        if constexpr (requires { q.spawn(std::move(f)); }) {
            return q.spawn(std::move(f));
        } else {
            return q.spawn(detail::task_of(std::move(f)));
        }
    }

    template<detail::TaskFactory F, class Q>
        requires req::declares<Q, family::task_queue> && (!std::is_const_v<Q>)
    SGCL_INLINE_HOT void go(F f, Q& q) {
        if constexpr (requires { q.go(std::move(f)); }) {
            q.go(std::move(f));
        } else {
            q.spawn(detail::task_of(std::move(f))).detach();
        }
    }
}
