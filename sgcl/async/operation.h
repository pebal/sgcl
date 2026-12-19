//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/aliases.h>

#include <cassert>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::detail {}

namespace sgcl::inline v1::async {
    namespace detail {
        using namespace sgcl::detail;

        // Whether this thread is a worker: declared in async/coroutine.h too and
        // defined inline in async/detail/scheduler_core.h, which every header
        // that makes an operation includes; read by wait()'s assertion below
        bool on_worker() noexcept;

        // The two ways an operation is carried out: its awaitable, for a
        // coroutine, or its blocking form, for a thread
        struct Awaited {};
        struct Blocking {};
        inline constexpr Awaited awaited = {};
        inline constexpr Blocking blocking = {};

        template<class How>
        inline constexpr bool is_awaited = std::is_same_v<How, Awaited>;

        // Whether awaiter_of (below) cannot throw: its operator co_await's
        // noexcept, or true for the awaitable itself
        template<class A>
        constexpr bool nothrow_awaiter_of() noexcept {
            if constexpr (requires (A& a) { a.operator co_await(); }) {
                return noexcept(std::declval<A&>().operator co_await());
            } else if constexpr (requires (A& a) { operator co_await(a); }) {
                return noexcept(operator co_await(std::declval<A&>()));
            } else {
                return true;
            }
        }

        // The awaiter of an awaitable: its operator co_await, member or
        // free, or the awaitable itself
        template<class A>
        decltype(auto) awaiter_of(A& a) noexcept(nothrow_awaiter_of<A>()) {
            if constexpr (requires { a.operator co_await(); }) {
                return a.operator co_await();
            } else if constexpr (requires { operator co_await(a); }) {
                return operator co_await(a);
            } else {
                return (a);
            }
        }

        // A value made where it is to live, by a call: what lets optional
        // hold an awaiter that can be neither copied nor moved
        template<class F>
        struct MadeBy {
            F& f;
            SGCL_INLINE_HOT operator std::invoke_result_t<F&, Awaited>() noexcept(std::is_nothrow_invocable_v<F&, Awaited>) {
                return f(awaited);
            }
        };
    }

    template<class F>
    class operation;

    namespace detail {
        // An operation of F: the only way to make one (operation's
        // constructor from F is private), since F is called with the tags
        // above, which are the library's own
        template<class F>
        operation<F> make_operation(F f) noexcept(std::is_nothrow_move_constructible_v<F>);
    }

    // An operation that may wait, one name for both ways of waiting:
    // `co_await op` in a task suspends the task and gives the worker back,
    // `op.wait()` on a thread blocks the thread. It is a description until
    // then (nothing is done by making it, hence nodiscard); the blocking
    // form goes to the operation's own blocking code, never through the
    // scheduler, so a thread that waits pays what the call alone costs.
    // F is called with detail::awaited for the awaitable (a task or an
    // awaiter) and with detail::blocking for the result of the wait; the
    // module's functions make it (detail::make_operation), a program only
    // gets one, moves it and carries it out.
    template<class F>
    class [[nodiscard]] operation {
        using Awaitable = std::invoke_result_t<F&, detail::Awaited>;
        using AwaiterRef = decltype(detail::awaiter_of(std::declval<Awaitable&>()));
        static constexpr bool Owned = !std::is_lvalue_reference_v<AwaiterRef>;
        using Awaiter = std::remove_cvref_t<AwaiterRef>;

        // What the coroutine's way does before the awaiter's await_ready:
        // the awaitable made by F, and an awaiter owned beside it moved in
        static constexpr bool NothrowMade = std::is_nothrow_constructible_v<Awaitable, detail::MadeBy<F>>
            && (!Owned || (detail::nothrow_awaiter_of<Awaitable>() && std::is_nothrow_constructible_v<Awaiter, AwaiterRef>));

    public:
        SGCL_INLINE_HOT operation(operation&& o) noexcept(std::is_nothrow_move_constructible_v<F>)
        : _f(std::move(o._f))
        , _pending(std::exchange(o._pending, false)) {
        }

        operation(const operation&) = delete;
        operation& operator=(const operation&) = delete;

        // An operation made and never carried out did nothing: a debug
        // build says so where it is dropped. A (void) cast silences
        // nodiscard, and `(void)f->close();` then closes nothing
        SGCL_INLINE_HOT ~operation() {
            assert(!_pending && "an operation made and never carried out: co_await it in a task or call .wait() on a thread");
        }

        // The thread's way: blocks until the operation is done, and returns
        // its result. Not from a task on a worker (rule 1 of async): a build
        // with assertions says so at the call, whether or not it would wait
        SGCL_INLINE_HOT decltype(auto) wait() && noexcept(std::is_nothrow_invocable_v<F&, detail::Blocking>) {
            assert(!detail::on_worker() && "wait() blocks the worker: co_await the operation from a task");
            _carried_out();
            return _f(detail::blocking);
        }

        // The coroutine's way (co_await): the awaitable made now, in place
        SGCL_INLINE_HOT bool await_ready() noexcept(NothrowMade && noexcept(std::declval<Awaiter&>().await_ready())) {
            _carried_out();
            _awaitable.emplace(detail::MadeBy<F>{_f});
            if constexpr (Owned) {
                _awaiter.emplace(detail::awaiter_of(*_awaitable));
            }
            return _get().await_ready();
        }

        template<class H>
        SGCL_INLINE_HOT decltype(auto) await_suspend(H h) noexcept(noexcept(std::declval<Awaiter&>().await_suspend(h))) {
            return _get().await_suspend(h);
        }

        SGCL_INLINE_HOT decltype(auto) await_resume() noexcept(noexcept(std::declval<Awaiter&>().await_resume())) {
            return _get().await_resume();
        }

    private:
        template<class G>
        friend operation<G> detail::make_operation(G f) noexcept(std::is_nothrow_move_constructible_v<G>);

        SGCL_INLINE_HOT explicit operation(F f) noexcept(std::is_nothrow_move_constructible_v<F>)
        : _f(std::move(f)) {
        }

        SGCL_INLINE_HOT void _carried_out() noexcept {
            _pending = false;
        }

        SGCL_INLINE_HOT Awaiter& _get() noexcept(Owned || detail::nothrow_awaiter_of<Awaitable>()) {
            if constexpr (Owned) {
                return *_awaiter;
            } else {
                return detail::awaiter_of(*_awaitable);
            }
        }

        F _f;
        optional<Awaitable> _awaitable;
        struct Empty {};
        [[no_unique_address]] std::conditional_t<Owned, optional<Awaiter>, Empty> _awaiter;
        bool _pending = true;   // in every build: the layout is the same with NDEBUG and without (DESIGN 571 point 4)
    };

}

namespace sgcl::inline v1::async::detail {
    template<class F>
    SGCL_INLINE_HOT operation<F> make_operation(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
        return operation<F>(std::move(f));
    }

    // An operation of two forms: co() the awaitable, block() the blocking
    // call; each captures what it needs
    template<class Co, class Block>
    SGCL_INLINE_HOT auto either(Co co, Block block) noexcept(std::is_nothrow_move_constructible_v<Co> && std::is_nothrow_move_constructible_v<Block>) {
        return make_operation([co = std::move(co), block = std::move(block)](auto how) mutable -> decltype(auto) {
            if constexpr (std::is_same_v<decltype(how), Awaited>) {
                return co();
            } else {
                return block();
            }
        });
    }
}
