//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/stored_exception.h>   // traced store of a caught exception (fix-x X1)
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/async/family.h>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A one-shot completion: a value (or an exception) that one side sets
    // once and any number of others wait for, the adapter between the
    // callback APIs of a platform (an I/O completion port, a dispatch
    // queue, JNI, a driver's completion routine, a C library with a
    // `void*` context) and `co_await`. The thread that has the result
    // calls set_value(v) or set_exception(e) and returns at once; a task
    // that waits writes `co_await p` and holds no thread until then; a
    // thread writes p.wait() and blocks; a select takes p.on_done(f) as a
    // case (select.h). Under it an event (event.h) with a value: a channel
    // of signals closed by the set, so that the three forms of the wait
    // are the channel's, lock-free, the waiters reclaimed by the
    // collector. No std::future: the promise is one object, the value
    // lives in it, and a waiter reads it there; a tracked_ptr value keeps
    // its object as any member would. Not the shape of std::promise (a
    // promise and a future apart), on purpose: a completion has one home,
    // and whoever has a copy of the handle may set it or wait for it.
    //
    // Exactly one setter wins: the first set_value or set_exception
    // claims the promise with a compare-exchange and stores; a second is
    // an error (asserted in debug builds; ignored in release, the first
    // value stands). The promise is a handle (below): a copy is the same
    // promise; it lives where a tracked_ptr may (on a stack, in a task, in
    // a managed object), and a foreign thread's callback holds it through
    // a box<async::promise<T>> (a `void*` context).
    namespace detail {
        // std::future_error(std::future_errc::broken_promise), thrown out of
        // line (<future> stays out of the header): what a promise that dies
        // in the sweep in progress answers to result() and wait() in a
        // destructor the sweep runs (README of core, rule 5)
        [[noreturn]] SGCL_API void throw_broken_promise();

        // The state and the waiting, shared by promise<T> and promise<void>
        class PromiseBase {
        public:
            PromiseBase() noexcept = default;
            PromiseBase(const PromiseBase&) = delete;
            PromiseBase& operator=(const PromiseBase&) = delete;

            // Whether the value or the exception is in
            SGCL_INLINE_HOT bool done() const noexcept {
                return _done.closed();
            }

            // The entries on the list of its waiters, live and dead (a task
            // or a thread at its wait, or one that has left it): the tests'
            // look at a wait reached (ChannelState::waiter_entries)
            size_t waiter_entries() const noexcept {
                return _done.waiter_entries();
            }

            // A case of a select: f() once the promise is done
            template<class F>
            SGCL_INLINE_HOT auto on_done(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
                return _done.on_receive(std::move(f));
            }

            // The exception in, unless the promise is set already: false
            // then, and nothing asserted (PromiseGuard: the code that took
            // the promise over may have set it before it failed)
            SGCL_API bool fail(std::exception_ptr e);

        protected:
            // The claim of the one setter: true for the first
            SGCL_INLINE_HOT bool _claim() noexcept {
                if (detail::dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                    return false;
                }
                int e = Pending;
                bool first = _state.compare_exchange_strong(e, Claimed, std::memory_order_acq_rel, std::memory_order_acquire);
                assert(first && "a promise is set once");
                return first;
            }

            // The value or the exception is stored: the waiters woken
            SGCL_INLINE_HOT void _publish() {
                _done.close();
            }

        public:
            // The exception in, the waiters not woken yet: publish() wakes
            // them. The blocking pool's job stores and publishes in two
            // steps, its thread counted among the pool's lookers between
            // them (blocking.h); true when this setter claimed the promise
            SGCL_INLINE_HOT bool store_exception(std::exception_ptr e) {
                if (_claim()) {
                    _error = std::move(e);
                    return true;
                }
                return false;
            }

            // The waiters woken, after store_value or store_exception
            SGCL_INLINE_HOT void publish() {
                _publish();
            }

        protected:

            // The thread's wait of wait() and result()
            SGCL_INLINE_HOT void _block() {
                assert(!detail::on_worker() && "wait() blocks the worker: co_await the promise from a task");
                (void)_done.receive().wait();
            }

            // The awaitable's wait: the channel's, with nothing returned
            class await_op {
            public:
                SGCL_INLINE_HOT bool await_ready() {
                    return _op.await_ready();
                }

                template<class P>
                SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                    return _op.await_suspend(h);
                }

                SGCL_INLINE_HOT void await_resume() {
                    _op.await_resume();
                }

            private:
                friend class PromiseBase;

                SGCL_INLINE_HOT explicit await_op(ChannelState<void>& ch) noexcept
                : _op(ch.receive()) {
                }

                decltype(std::declval<ChannelState<void>&>().receive()) _op;
            };

            SGCL_INLINE_HOT await_op _await() noexcept {
                return await_op(_done);
            }

            sgcl::detail::StoredException _error;   // traced (core/detail/stored_exception.h)

        private:
            enum State : int { Pending, Claimed };

            std::atomic<int> _state = {Pending};
            ChannelState<void> _done{ChannelLinked{}, 0};   // linked by promise() (link())

        public:
            // the channel's lists linked: once, by the code that made the
            // state, right after make_tracked (ChannelState::link)
            SGCL_INLINE_HOT void link() noexcept {
                _done.link();
            }
        };
    }

    namespace detail {
        template<class T>
        class PromiseState
        : public PromiseBase {
        public:
            using value_type = T;

            PromiseState() noexcept = default;

            // The value in, the waiters woken; the first setter only
            SGCL_INLINE_HOT void set_value(const T& v) {
                _set(T(v));
            }

            SGCL_INLINE_HOT void set_value(T&& v) {
                _set(T(std::move(v)));
            }

            SGCL_INLINE_HOT void set_exception(std::exception_ptr e) {
                assert(e && "a promise is set with an exception, never with a null exception_ptr: result() would have neither");
                if (_claim()) {
                    _error = std::move(e);
                    _publish();
                }
            }

            // The value, or what was set as the exception, rethrown: waited
            // for first, on this thread, when the promise is not done yet (as
            // wait() does); a reference into the promise, so that the value
            // has one home whoever reads it (a lone reader may move it out)
            SGCL_INLINE_HOT T& result() {
                if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a promise that dies with it: the broken promise, nothing read (README of core, rule 5)
                    detail::throw_broken_promise();
                }
                if (!done()) {
                    _block();
                }
                if (_error) {
                    std::rethrow_exception(_error);
                }
                return *_value;
            }

            // Waits for the set, on this thread, and gives the value, or
            // rethrows what was set as the exception. Not from a task on a
            // worker (co_await it there)
            // (result()'s: a promise done already is read without the
            // channel's receive, which a closed channel answers at once
            // but only after its own look at its lists)
            SGCL_INLINE_HOT T& wait() {
                assert(!detail::on_worker() && "wait() blocks the worker: co_await the promise from a task");
                return result();
            }

            // `co_await p`: the task suspended until the promise is done, no
            // thread held, then the value or the exception
            class awaiter {
            public:
                SGCL_INLINE_HOT bool await_ready() {
                    return _op.await_ready();
                }

                template<class P>
                SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                    return _op.await_suspend(h);
                }

                SGCL_INLINE_HOT T& await_resume() {
                    _op.await_resume();
                    return _p->result();
                }

            private:
                friend class PromiseState;

                SGCL_INLINE_HOT explicit awaiter(PromiseState& p) noexcept
                : _p(&p)
                , _op(p._await()) {
                }

                PromiseState* _p;
                await_op _op;
            };

            SGCL_INLINE_HOT awaiter operator co_await() noexcept {
                return awaiter(*this);
            }

            // The value in, the waiters not woken yet (PromiseBase::
            // store_exception, publish): true when this setter claimed
            SGCL_INLINE_HOT bool store_value(T&& v) {
                return _store(std::move(v));
            }

        private:
            void _set(T v) {
                if (_store(std::move(v))) {
                    _publish();
                }
            }

            bool _store(T&& v) {
                if (!_claim()) {
                    return false;
                }
                try {
                    _value.emplace(std::move(v));
                } catch (...) {
                    _error = std::current_exception();   // a move that throws: what the waiters get, the promise set all the same (claimed and never published, they would wait for good)
                }
                return true;
            }

            optional<T> _value;
        };

        // A promise of nothing: a completion without a value
        template<>
        class PromiseState<void>
        : public PromiseBase {
        public:
            using value_type = void;

            PromiseState() noexcept = default;

            SGCL_INLINE_HOT void set_value() {
                if (_claim()) {
                    _publish();
                }
            }

            // The set without the wake (PromiseBase::publish): true when
            // this setter claimed
            SGCL_INLINE_HOT bool store_value() noexcept {
                return _claim();
            }

            SGCL_INLINE_HOT void set_exception(std::exception_ptr e) {
                assert(e && "a promise is set with an exception, never with a null exception_ptr: result() would have neither");
                if (_claim()) {
                    _error = std::move(e);
                    _publish();
                }
            }

            // Rethrows what was set as the exception, if anything: waited for
            // first, on this thread, when the promise is not done yet
            SGCL_INLINE_HOT void result() {
                if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a promise that dies with it: the broken promise, nothing read (README of core, rule 5)
                    detail::throw_broken_promise();
                }
                if (!done()) {
                    _block();
                }
                if (_error) {
                    std::rethrow_exception(_error);
                }
            }

            // Waits for the set, on this thread, and rethrows what was set as
            // the exception; not from a task on a worker
            SGCL_INLINE_HOT void wait() {
                assert(!detail::on_worker() && "wait() blocks the worker: co_await the promise from a task");
                result();   // result()'s look at done() first, as promise<T>'s wait()
            }

            class awaiter {
            public:
                SGCL_INLINE_HOT bool await_ready() {
                    return _op.await_ready();
                }

                template<class P>
                SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                    return _op.await_suspend(h);
                }

                SGCL_INLINE_HOT void await_resume() {
                    _op.await_resume();
                    _p->result();
                }

            private:
                friend class PromiseState;

                SGCL_INLINE_HOT explicit awaiter(PromiseState& p) noexcept
                : _p(&p)
                , _op(p._await()) {
                }

                PromiseState* _p;
                await_op _op;
            };

            SGCL_INLINE_HOT awaiter operator co_await() noexcept {
                return awaiter(*this);
            }
        };
    }

    // The handle of a promise: one word, a tracked_ptr to the state
    // (detail::PromiseState, where the value lives), which copies share —
    // the side that sets and the sides that wait each hold one: a task's
    // parameter by value, a member of a managed object, a local; in a
    // global, a std container or a C callback's context, a
    // box<async::promise<T>>. Made empty (not set) by its constructor.
    template<class T = void>
    class promise {
        using State = detail::PromiseState<T>;

    public:
        using families = sgcl::families<family::completion>;

        using value_type = T;
        using awaiter = typename State::awaiter;

        SGCL_INLINE_HOT promise() noexcept
        : _s(make_tracked<State>()) {
            ::sgcl::detail::nonnull(_s)->link();   // before the state is given to anyone
        }

        promise(const promise&) noexcept = default;
        promise(promise&&) noexcept = default;
        promise& operator=(const promise&) noexcept = default;
        promise& operator=(promise&&) noexcept = default;

        // The value in, the waiters woken; the first setter only
        SGCL_INLINE_HOT void set_value(const T& v) const {
            ::sgcl::detail::nonnull(_s)->set_value(v);
        }

        SGCL_INLINE_HOT void set_value(T&& v) const {
            ::sgcl::detail::nonnull(_s)->set_value(std::move(v));
        }

        SGCL_INLINE_HOT void set_exception(std::exception_ptr e) const {
            ::sgcl::detail::nonnull(_s)->set_exception(std::move(e));
        }

        // Whether the value or the exception is in
        SGCL_INLINE_HOT bool done() const noexcept {
            return ::sgcl::detail::nonnull(_s)->done();
        }

        // A case of a select: f() once the promise is done
        template<class F>
        SGCL_INLINE_HOT auto on_done(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return ::sgcl::detail::nonnull(_s)->on_done(std::move(f));
        }

        // The value, waited for first when the promise is not done; a
        // reference into the state, the value's one home
        SGCL_INLINE_HOT T& result() const {
            return ::sgcl::detail::nonnull(_s)->result();
        }

        // Waits for the set, on this thread (not from a task on a worker:
        // co_await it there), and gives the value or rethrows
        SGCL_INLINE_HOT T& wait() const {
            return ::sgcl::detail::nonnull(_s)->wait();
        }

        awaiter operator co_await() const noexcept {
            return ::sgcl::detail::nonnull(_s)->operator co_await();
        }

        // The same promise: the same state
        SGCL_INLINE_HOT friend bool operator==(const promise& a, const promise& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT promise(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<State> _s;
    };

    // A promise of nothing: a completion without a value
    template<>
    class promise<void> {
        using State = detail::PromiseState<void>;

    public:
        using families = sgcl::families<family::completion>;

        using value_type = void;
        using awaiter = State::awaiter;

        SGCL_INLINE_HOT promise() noexcept
        : _s(make_tracked<State>()) {
            ::sgcl::detail::nonnull(_s)->link();   // before the state is given to anyone
        }

        promise(const promise&) noexcept = default;
        promise(promise&&) noexcept = default;
        promise& operator=(const promise&) noexcept = default;
        promise& operator=(promise&&) noexcept = default;

        SGCL_INLINE_HOT void set_value() const {
            ::sgcl::detail::nonnull(_s)->set_value();
        }

        SGCL_INLINE_HOT void set_exception(std::exception_ptr e) const {
            ::sgcl::detail::nonnull(_s)->set_exception(std::move(e));
        }

        SGCL_INLINE_HOT bool done() const noexcept {
            return ::sgcl::detail::nonnull(_s)->done();
        }

        template<class F>
        SGCL_INLINE_HOT auto on_done(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return ::sgcl::detail::nonnull(_s)->on_done(std::move(f));
        }

        SGCL_INLINE_HOT void result() const {
            ::sgcl::detail::nonnull(_s)->result();
        }

        SGCL_INLINE_HOT void wait() const {
            ::sgcl::detail::nonnull(_s)->wait();
        }

        awaiter operator co_await() const noexcept {
            return ::sgcl::detail::nonnull(_s)->operator co_await();
        }

        SGCL_INLINE_HOT friend bool operator==(const promise& a, const promise& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT promise(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<State>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<State>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<State> _s;
    };

    namespace detail {
        // A promise some code of the library took over (the leader of a
        // singleflight call, of a cache's load), set on every path out of
        // it: the waiters must never wait for good (exception policy: a
        // copy or a move of the value may throw, and the state stays
        // whole). The code sets it through the guard; a set whose copy of
        // the value throws sets the promise with that exception and
        // rethrows it; fail(e), from the code's catch, sets it with what
        // the code ended with; a guard that goes with the promise still
        // unset (a path that set nothing) sets it with a runtime_error.
        // Every set wakes the waiters quietly (QuietWakes: a waiting task
        // whose wake cannot start the workers runs at their next start):
        // a close that threw at one wake left the waiters after it on the
        // list unwoken, and the sets with an exception run in a destructor
        // or in the code's catch, whose cleanup after them (a cache's
        // flight taken out) a throw would skip; they throw nothing. On a
        // stack or in a coroutine's frame, as a handle is
        template<class T>
        class PromiseGuard {
        public:
            SGCL_INLINE_HOT explicit PromiseGuard(const tracked_ptr<PromiseState<T>>& p) noexcept
            : _p(p) {
            }

            SGCL_INLINE_HOT explicit PromiseGuard(promise<T>& p) noexcept
            : _p(sgcl::detail::HandleWord::word(p)) {
            }

            PromiseGuard(const PromiseGuard&) = delete;
            PromiseGuard& operator=(const PromiseGuard&) = delete;

            ~PromiseGuard() {   // run by the sweep: nothing for a state that dies with it (README, rule 5)
                if (_p && !detail::dies_in_sweep(_p.get()) && !_p->done()) {
                    fail(std::make_exception_ptr(runtime_error("sgcl::async: the promise was left unset by the code that took it over")));
                }
            }

            template<class... A>
            void set_value(A&&... a) {
                try {
                    QuietWakes quiet;
                    _p->set_value(std::forward<A>(a)...);
                } catch (...) {
                    fail(std::current_exception());   // the copy of the value threw before the claim: the waiters get what it threw
                    throw;
                }
            }

            SGCL_INLINE_HOT void set_exception(std::exception_ptr e) noexcept {
                QuietWakes quiet;
                _p->set_exception(std::move(e));
            }

            // The promise set with e unless it is set already (false then)
            SGCL_INLINE_HOT bool fail(std::exception_ptr e) noexcept {
                QuietWakes quiet;
                return _p->fail(std::move(e));
            }

        private:
            tracked_ptr<PromiseState<T>> _p;
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::promise<int>) == 8);
    static_assert(alignof(sgcl::async::promise<int>) == 8);
}
#endif
// ABI layout end
