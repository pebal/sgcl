//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/operation.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/stored_exception.h>   // traced store of a caught exception (fix-x X1)
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/family.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/semaphore.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/wait_group.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // Structured concurrency, the way Go's errgroup and Kotlin's
    // coroutineScope have it: a scope that owns the tasks it spawns. A
    // group is made under a token (`task_group g(token)`: a child
    // stop_source, stopped with the caller's), `g.go(t)` starts a
    // child on the scheduler and counts it, and the wait for the group
    // (`g.wait()` on a thread, `co_await g` in a task,
    // `g.on_done(f)` as a case of a select) is the wait for every child.
    // The first child that throws requests the stop of the group, which
    // the others see through `g.token()` and leave; the wait rethrows
    // that first exception once every child has finished, so nothing of
    // the scope runs on past it and no exception is lost. The children
    // report nothing but through their own side effects (a channel, an
    // object they were given), as errgroup's do: a result that must come
    // back is when_all's business (when.h).
    //
    // The state of a group (its stop source, the count of the children
    // and the first exception) is a managed object that every child holds
    // through its frame, so the group object itself may go while
    // children run: its destructor requests the stop of the scope and
    // lets them finish on their own, their frames the collector's once
    // they are done (the way a coroutineScope cancelled by its parent
    // ends). That is the fallback, not the way to use it: a scope is
    // waited for, as errgroup's Wait is called, and a child that is
    // stopped this way still refers to whatever the caller gave it
    // (a channel on the caller's stack, say), which must outlive it.
    //
    // What a spawn costs: the child's frame and one more, the runner's,
    // a small task that awaits the child, records its exception and
    // counts it off; the runner is run on the calling thread to its
    // first suspension (which puts the child on the scheduler) and let
    // go of, so that the child's finish resumes the runner as its
    // continuation: two frames and two turns of the scheduler per child,
    // as `co_await` of a spawned task costs.
    //
    // A group made with a limit (errgroup's SetLimit) runs at most that many
    // children at once: a slot is a permit of a semaphore in the state,
    // which the runner awaits before it starts its child and gives back
    // when the child ends. go() never waits for a slot (a call cannot, and a
    // task that waits in it would hold its worker): a child past the limit
    // is counted at once and its runner waits in the semaphore's list, the
    // children starting in the order of go(). try_go() starts a child only
    // when a slot is free now (errgroup's TryGo). The waiting runners are
    // held by the semaphore's waiters through tracked words, no root: a group
    // abandoned with children waiting is collected whole.
    namespace detail {
        struct GroupState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(GroupState) == 96);
                static_assert(alignof(GroupState) == 8);
                static_assert(offsetof(GroupState, source) == 0);
                static_assert(offsetof(GroupState, slots) == 8);
                static_assert(offsetof(GroupState, limit) == 56);
                static_assert(offsetof(GroupState, running) == 64);
                static_assert(offsetof(GroupState, failed) == 80);
                static_assert(offsetof(GroupState, error) == 88);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            SGCL_INLINE_HOT explicit GroupState(const stop_token& parent, size_t limit = 0)
            : source(parent)
            , slots(limit ? limit : 1)
            , limit(limit) {
            }

            stop_source source;
            semaphore slots;          // a limit's slots
            const size_t limit;       // 0: none
            WaitGroupState running;
            std::atomic<bool> failed = {false};
            sgcl::detail::StoredException error;   // traced (core/detail/stored_exception.h); the first exception, written by the child that claimed `failed`, read after the wait

            // The child's exception, the first one kept, and the stop of
            // the scope requested
            SGCL_API void fail(std::exception_ptr e);

            SGCL_API void rethrow();
        };

        // A child in its group: awaited, its exception recorded, counted
        // off. Nothing of the state is touched past the count: the wait
        // may return and the group go the moment it reaches zero
        template<class T>
        task<> run_in_group(task<T> t, tracked_ptr<GroupState> state, bool slot_taken) {
            if (state->limit && !slot_taken) {
                co_await state->slots.acquire();
            }
            try {
                co_await t;
            } catch (...) {
                state->fail(std::current_exception());
            }
            if (state->limit) {
                detail::QuietWakes quiet;   // the end of a task throws nothing: a runner woken where the workers cannot start runs at the next start
                state->slots.release();
            }
            state->running.done();
        }
    }

    class task_group {
    public:
        using families = sgcl::families<family::completion, family::stoppable_source>;

        // A scope under the token: its own source is a child of the
        // token's, stopped with it (and at once when it is stopped
        // already); an empty token, the default, is a scope on its own
        SGCL_INLINE_HOT explicit task_group(const stop_token& parent = stop_token())
        : _s(make_tracked<detail::GroupState>(parent)) {
        }

        // A scope that runs at most `limit` children at once (0: no limit),
        // on its own or under the token
        SGCL_INLINE_HOT explicit task_group(size_t limit)
        : _s(make_tracked<detail::GroupState>(stop_token(), limit)) {
        }

        SGCL_INLINE_HOT task_group(const stop_token& parent, size_t limit)
        : _s(make_tracked<detail::GroupState>(parent, limit)) {
        }

        task_group(const task_group&) = delete;
        task_group& operator=(const task_group&) = delete;

        // The scope ends: children still running are told to stop and
        // let go of (see above); a group waited for has none. noexcept, as
        // a destructor is: the stop wakes the children waiting on the
        // token (a list), and a wake that cannot start the workers throws
        // nothing in a QuietWakes scope, so that every child is woken; they
        // run at the next start. Run by the sweep (a group in an abandoned
        // frame), nothing for a state that dies with it (README, rule 5)
        SGCL_INLINE_HOT ~task_group() {
            if (!detail::dies_in_sweep(_s.get()) && ::sgcl::detail::nonnull(_s)->running.count() > 0) {
                detail::QuietWakes quiet;
                ::sgcl::detail::nonnull(_s)->source.request_stop();
            }
        }

        // A child: started on the scheduler and counted, with no handle
        // given back, as sgcl::async::go starts a task (spawn is the name
        // of the forms that hand one back); a task nobody spawned, or one
        // spawned already. Its result, if it has one, is dropped; its
        // exception is the group's
        // With a limit, a child past it waits for a slot inside the group
        // (started when one frees, in the order of go)
        template<class T>
        SGCL_INLINE_HOT void go(task<T> t) {
            _start(std::move(t), false);
        }

        // The same for a coroutine function with captures (sgcl::async::go)
        template<detail::TaskFactory F>
        SGCL_INLINE_HOT void go(F f) {
            go(detail::task_of(std::move(f)));
        }

        // A child started only when a slot is free now (always, without a
        // limit): true; false and the task dropped, never started, when the
        // limit is full (errgroup's TryGo). The factory of the second form is
        // called only when the child starts
        template<class T>
        SGCL_INLINE_HOT bool try_go(task<T> t) {
            if (::sgcl::detail::nonnull(_s)->limit && !::sgcl::detail::nonnull(_s)->slots.try_acquire()) {
                return false;
            }
            _start(std::move(t), true);
            return true;
        }

        template<detail::TaskFactory F>
        SGCL_INLINE_HOT bool try_go(F f) {
            if (::sgcl::detail::nonnull(_s)->limit && !::sgcl::detail::nonnull(_s)->slots.try_acquire()) {
                return false;
            }
            _start(detail::task_of(std::move(f)), true);
            return true;
        }

        // The most children at once, 0 for no limit
        SGCL_INLINE_HOT size_t limit() const noexcept {
            return ::sgcl::detail::nonnull(_s)->limit;
        }

        // The token the children are given: stopped by the first
        // exception, by request_stop(), by the parent, or by the
        // group's end
        SGCL_INLINE_HOT stop_token token() const noexcept {
            return ::sgcl::detail::nonnull(_s)->source.token();
        }

        // The stop of the whole scope, by hand
        SGCL_INLINE_HOT void request_stop() {
            ::sgcl::detail::nonnull(_s)->source.request_stop();
        }

        SGCL_INLINE_HOT bool stop_requested() const noexcept {
            return ::sgcl::detail::nonnull(_s)->source.stop_requested();
        }

        // The children not yet finished, those waiting for a slot included
        SGCL_INLINE_HOT size_t count() const noexcept {
            return (size_t)::sgcl::detail::nonnull(_s)->running.count();
        }

        // Waits for every child, then rethrows the first exception a child
        // threw, if any: `g.wait()` on a thread (not from a task on a
        // worker, which it would block), `co_await g` in a task, as a task
        // is waited for
        SGCL_API void wait();

        SGCL_INLINE_HOT auto operator co_await() noexcept {
            return detail::either([this] { return _co_wait(); }, [this] { wait(); });
        }

        // A case of a select: f() when every child has finished; the
        // exception, if any, is rethrown by the wait that follows
        // (`g.wait()` returns at once then)
        template<class F>
        SGCL_INLINE_HOT auto on_done(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return ::sgcl::detail::nonnull(_s)->running.on_done(std::move(f));
        }

    private:
        tracked_ptr<detail::GroupState> _s;

        template<class T>
        SGCL_INLINE_HOT void _start(task<T> t, bool slot_taken) {
            task<> runner = detail::run_in_group(std::move(t), _s, slot_taken);   // made before the count
            ::sgcl::detail::nonnull(_s)->running.add();
            runner.resume();   // to its first suspension: the child put on the scheduler (or the runner on the slots' list), the runner its continuation; the runner takes this task's header first (task::resume), so the child inherits the executor and the task-locals
            runner.detach();
        }

        // the two halves of the operations above: a thread's and a task's
        SGCL_API task<> _co_wait();
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::task_group) == 8);
    static_assert(alignof(sgcl::async::task_group) == 8);
}
#endif
// ABI layout end
