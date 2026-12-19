//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/scheduler.h>   // runtime_exiting
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cassert>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // The select of Go: a wait on several channels at once, for a thread
    // (`select(...)`, which blocks) or a coroutine (`co_await
    // select(...)`), each case a channel's `on_receive(f)` or
    // `on_send(v, f)` (channel.h) and at most one `otherwise(f)`, the
    // case taken when no other can be served at once (Go's default).
    // The case served runs its body, on the calling thread or, for a
    // coroutine, on the worker that resumes it, and the select returns the
    // case's index. Among several cases ready at once one is chosen at
    // random, so that no channel starves another.
    //
    // No lock, as the channel has none: the cases are one waiter per
    // channel, on that channel's list, all sharing one state
    // (detail::SelectState); the channel that serves a case wins it by a
    // compare-exchange on that state, and the other cases' waiters stay
    // on their lists as dead entries, dropped when a take reaches them;
    // the select counts them on their lists, and a list is swept once
    // they reach its live entries (channel.h: Waiters::died): what keeps
    // bounded the list of a channel nobody takes from (a stop token's).
    // A select that registered and then finds a case ready cancels the
    // state and looks again; the state is published to the channels
    // (Pending) only after that look, by a compare-exchange from
    // Registering: a close, or a claim on a thread that sweeps, that met
    // a case meanwhile marked the state Missed rather than wait for the
    // registration (whose pushes make managed memory, which at the memory
    // ceiling waits for the collection whose sweep may be that close), and
    // the select then looks again (channel.h: Waiter; package 1518).
    template<class F>
    class otherwise_case {
    public:
        static constexpr bool is_otherwise = true;

        SGCL_INLINE_HOT explicit otherwise_case(F f) noexcept(std::is_nothrow_move_constructible_v<F>)
        : _f(std::move(f)) {
        }

        SGCL_INLINE_HOT void run() {
            _f();
        }

    private:
        F _f;
    };

    template<class F>
    SGCL_INLINE_HOT otherwise_case<F> otherwise(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
        return otherwise_case<F>(std::move(f));
    }

    namespace detail {
        template<class C>
        concept IsOtherwise = requires { C::is_otherwise; };

        // What a select takes as a case: what the module's waits give for
        // one (a receiver's on_receive, a channel's on_send, a promise's
        // on_done, a mutex's on_lock, timeout, ...: a case over the
        // channel_type it waits on, a receive or a send), or otherwise
        template<class C>
        concept SelectCase = IsOtherwise<C> || requires(const C& c) {
            { C::is_send } -> std::convertible_to<bool>;
            { c.ch() } -> std::same_as<typename C::channel_type&>;
        };

        // A receive case of a queue whose wait ends at the end of the
        // program (delay_queue.h: DelayState::closed_at_exit)
        template<class C>
        concept ClosedAtExit = !IsOtherwise<C> && requires { C::channel_type::closed_at_exit; } && !C::is_send;

        // Fairness: the case looked at first is a random one
        SGCL_API uint32_t select_random() noexcept;

        template<class... Cases>
        class Select {
            static constexpr size_t N = sizeof...(Cases);
            static constexpr size_t Otherwise = [] {
                size_t i = 0, found = N;
                ((IsOtherwise<Cases> ? found = i : 0, ++i), ...);
                return found;
            }();
            // The first case whose queue ends its wait at the end of the
            // program (a delay queue's: DelayState::closed_at_exit), N for none
            static constexpr size_t ExitCase = [] {
                size_t i = 0, found = N;
                ((found == N && ClosedAtExit<Cases> ? found = i : 0, ++i), ...);
                return found;
            }();
            static_assert(N > 0, "a select needs a case");
            static_assert(((IsOtherwise<Cases> ? 1 : 0) + ...) <= 1, "one otherwise at most");

        public:
            SGCL_INLINE_HOT explicit Select(Cases... cases) noexcept((std::is_nothrow_move_constructible_v<Cases> && ...))
            : _cases(std::move(cases)...) {
            }

            // The blocking form: the index of the case served. The state
            // is Registering from the pushes to the look, as the awaitable
            // form's is: no channel claims a case before the look. A case
            // claimed through one channel in the middle of the pushes made
            // the look's cancel fail; the taker that put the case back
            // looked at its own channel's close alone, and a close the look
            // had seen on another channel (a case not yet pushed when that
            // close walked its list) was missed, the select waiting on
            size_t wait() {
                // a select with an otherwise case never waits (_try_any serves it): not asserted
                assert((Otherwise < N || !detail::on_worker()) && "wait() blocks the worker: co_await the select from a task");
                for (;;) {
                    if (_try_any()) {
                        return _result;
                    }
                    tracked_ptr state = make_tracked<SelectState>();
                    state->state.store(SelectState::Registering, std::memory_order_relaxed);
                    _register(state);
                    std::atomic_thread_fence(std::memory_order_seq_cst);   // the pushes before the looks (channel.h: _fence)
                    if (_any_ready()) {
                        state->state.store(SelectState::Cancelled, std::memory_order_release);   // nobody claimed a case: a claim waits for Pending
                        _died(N);
                        _take_back();
                        continue;
                    }
                    if constexpr (ExitCase < N) {
                        if (detail::runtime_exiting()) [[unlikely]] {
                            // The end of the program (scheduler.h:
                            // runtime_exit): no timer fires any more, so a
                            // delay queue with nothing due never serves its
                            // case; the first such case is served as a closed
                            // queue's, the queue left open, as its blocking
                            // receive answers (DESIGN 1092). Channel cases
                            // alone keep waiting: a sender may still come
                            state->state.store(SelectState::Cancelled, std::memory_order_release);
                            _died(N);
                            _take_back();
                            _serve_at_exit<ExitCase>();
                            return _result;
                        }
                    }
                    if (!_publish(*state)) {
                        _died(N);   // a close, or a serve on a thread that sweeps, met a case registering (Missed): cancelled, looked at again
                        _take_back();
                        continue;
                    }
                    sgcl::detail::parked([&] { state->signal.wait(0, std::memory_order_acquire); });
                    _died(state->winner);
                    return _finish(state->winner);
                }
            }

            // The awaitable form: co_await gives the index of the case served
            SGCL_INLINE_HOT bool await_ready() {
                return _try_any();
            }

            // The state is Registering from the pushes to the look, so
            // that no channel serves a case before the look is done
            // (channel.h: Waiter); once it is Pending another thread may
            // serve a case and hand the coroutine to the scheduler, and
            // nothing of the frame (this awaiter) is touched past that
            template<class P>
            bool await_suspend(std::coroutine_handle<P> h) {
                for (;;) {
                    tracked_ptr state = make_tracked<SelectState>();
                    state->state.store(SelectState::Registering, std::memory_order_relaxed);
                    state->frame = frame_of(h);
                    _state = state;
                    auto locals = _prepare(state);
                    _push(locals);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (!_any_ready(locals)) {
                        if (_publish(*state)) {
                            return true;   // suspended: served, or woken by a close, later
                        }
                        // a close, or a serve on a thread that sweeps, met a case registering (Missed): cancelled, looked at again
                    }
                    state->state.store(SelectState::Cancelled, std::memory_order_release);
                    state->frame = nullptr;   // no claim succeeds now: the dead entries keep no frame
                    _died(N);
                    _take_back();
                    _state = nullptr;
                    if (_try_any()) {
                        return false;
                    }
                }
            }

            SGCL_INLINE_HOT size_t await_resume() {
                if (_state) {
                    _died(::sgcl::detail::nonnull(_state)->winner);
                    return _finish(::sgcl::detail::nonnull(_state)->winner);
                }
                return _result;
            }

        private:
            template<size_t I>
            using Case = tuple_element_t<I, tuple<Cases...>>;

            // The state published to the channels after the look: a
            // compare-exchange from Registering, which fails when a close,
            // or a claim on a thread that sweeps, met a case meanwhile and
            // marked the state Missed rather than wait for this
            // registration (channel.h: Waiter; package 1518): the state
            // then cancelled, and the select looks again, where the read of
            // the mark makes the marker's close or element seen (the
            // state stays Missed, dead for every taker). A close
            // before the look is seen by the look (the fence protocol); one
            // between the look and this publication marks; one after it
            // finds the state Pending and claims the case
            SGCL_INLINE_HOT static bool _publish(SelectState& state) noexcept {
                int e = SelectState::Registering;
                if (state.state.compare_exchange_strong(e, SelectState::Pending, std::memory_order_acq_rel, std::memory_order_acquire)) [[likely]] {
                    return true;
                }
                return false;   // Missed: dead for every taker, as Cancelled
            }

            // A send case's element moved into its waiter and back: the
            // element's own operations, the only throws of the
            // registration and of its taking back
            template<size_t I>
            SGCL_INLINE_HOT static constexpr bool _nothrow_case() noexcept {
                if constexpr (IsOtherwise<Case<I>>) {
                    return true;
                } else if constexpr (Case<I>::is_send) {
                    using T = typename Case<I>::channel_type::value_type;
                    return std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>;
                } else {
                    return true;
                }
            }

            SGCL_INLINE_HOT static constexpr bool _nothrow_cases() noexcept {
                return []<size_t... Is>(std::index_sequence<Is...>) {
                    return (_nothrow_case<Is>() && ...);
                }(std::make_index_sequence<N>());
            }

            // One case tried without waiting: served (its body run, the
            // index kept) or not
            template<size_t I>
            bool _try() {
                auto& c = std::get<I>(_cases);
                if constexpr (IsOtherwise<Case<I>>) {
                    return false;
                } else {
                    auto& ch = c.ch();
                    if (detail::dies_in_sweep(&ch)) [[unlikely]] {   // a select a destructor the sweep runs, on a channel that dies with it: nothing of the channel touched, its case served as a closed channel's (README of core, rule 5)
                        if constexpr (requires { Case<I>::channel_type::closed_is_grant; }) {
                            return false;   // a semaphore's signal: its close is the grant, never given by a dying one
                        } else if constexpr (Case<I>::is_send) {
                            _result = I;
                            c.run(false);
                            return true;
                        } else {
                            _result = I;
                            c.run(nullopt);
                            return true;
                        }
                    }
                    if constexpr (Case<I>::is_send) {
                        if (ch._try_send_tested(c.value())) {   // tested above; a closed channel refused in the exchange of the tail (channel.h: Closed)
                            _result = I;
                            c.run(true);
                            return true;
                        }
                        if (ch._is_closed()) {
                            _result = I;
                            c.run(false);
                            return true;
                        }
                        return false;
                    } else {
                        auto v = ch._try_receive();
                        if (!v && ch._is_closed()) {
                            v = ch._receive_closed();   // what was sent before the close, to the last element (channel.h)
                            _result = I;
                            c.run(std::move(v));
                            return true;
                        }
                        if (v) {
                            _result = I;
                            c.run(std::move(v));
                            return true;
                        }
                        return false;
                    }
                }
            }

            // A switch over the cases: _try<I> needs I as a template
            // argument (std::get<I> on the tuple of cases), and i is a
            // value, so the fold spells out `if (i == 0) _try<0>(); else if
            // (i == 1) ...`, the `|| ...` stopping at the first match. The
            // value of the whole expression is nothing; served is the result.
            template<size_t... Is>
            SGCL_INLINE_HOT bool _try_at(size_t i, std::index_sequence<Is...>) {
                bool served = false;
                (void)((i == Is && (served = _try<Is>(), true)) || ...);
                return served;
            }

            // The cases in a random order; then the otherwise, if there is one
            bool _try_any() {
                size_t start = select_random() % N;
                for (size_t k = 0; k < N; ++k) {
                    if (_try_at((start + k) % N, std::make_index_sequence<N>())) {
                        return true;
                    }
                }
                if constexpr (Otherwise < N) {
                    _result = Otherwise;
                    std::get<Otherwise>(_cases).run();
                    return true;
                }
                return false;
            }

            // A waiter per case, made and filled but not yet on a list, and
            // what the pushes and the looks need, apart from the frame
            template<class C>
            struct Local {
                typename C::channel_type* ch = nullptr;
                typename C::channel_type::WaiterPtr waiter;
            };

            struct NoLocal {};

            template<size_t I>
            auto _prepare_one(const tracked_ptr<SelectState>& state) noexcept(_nothrow_cases()) {
                auto& c = std::get<I>(_cases);
                if constexpr (IsOtherwise<Case<I>>) {
                    return NoLocal{};
                } else {
                    Local<Case<I>> l;
                    l.ch = &c.ch();
                    l.waiter = make_tracked<typename Case<I>::channel_type::Waiter>();
                    l.waiter->select = state;
                    l.waiter->index = I;
                    if constexpr (Case<I>::is_send) {
                        l.waiter->value.emplace(std::move(c.value()));
                    }
                    c.waiter = l.waiter;
                    return l;
                }
            }

            template<size_t... Is>
            SGCL_INLINE_HOT auto _prepare(const tracked_ptr<SelectState>& state, std::index_sequence<Is...>) noexcept(_nothrow_cases()) {
                return tuple(_prepare_one<Is>(state)...);
            }

            SGCL_INLINE_HOT auto _prepare(const tracked_ptr<SelectState>& state) noexcept(_nothrow_cases()) {
                assert(_one_direction_per_channel() && "a select with a send and a receive on one channel would serve itself: each looks at the other's waiter and neither is taken (Go's blocks)");
                return _prepare(state, std::make_index_sequence<N>());
            }

            template<size_t I, class L>
            SGCL_INLINE_HOT static void _push_one(L& l) noexcept {
                if constexpr (!std::is_same_v<L, NoLocal>) {
                    if (detail::dies_in_sweep(l.ch)) [[unlikely]] {   // a select a destructor the sweep runs, on a channel that dies with it: its case not ready, nothing of the channel touched (README of core, rule 5)
                        return;
                    }
                    if constexpr (Case<I>::is_send) {
                        l.ch->_senders.push(l.waiter);
                    } else {
                        l.ch->_receivers.push(l.waiter);
                    }
                }
            }

            template<class Locals>
            SGCL_INLINE_HOT static void _push(Locals& locals) noexcept {
                [&]<size_t... Is>(std::index_sequence<Is...>) {
                    (_push_one<Is>(std::get<Is>(locals)), ...);
                }(std::make_index_sequence<N>());
            }

            template<size_t I, class L>
            SGCL_INLINE_HOT static bool _ready_one(const L& l) noexcept {
                if constexpr (std::is_same_v<L, NoLocal>) {
                    return false;
                } else if (detail::dies_in_sweep(l.ch)) [[unlikely]] {   // a select a destructor the sweep runs, on a channel that dies with it: its case not ready, nothing of the channel touched (README of core, rule 5)
                    return false;
                } else if constexpr (Case<I>::is_send) {
                    return l.ch->_something_to_send_to();
                } else {
                    return l.ch->_something_to_receive();
                }
            }

            template<class Locals>
            SGCL_INLINE_HOT static bool _any_ready(const Locals& locals) noexcept {
                return [&]<size_t... Is>(std::index_sequence<Is...>) {
                    return (_ready_one<Is>(std::get<Is>(locals)) || ...);
                }(std::make_index_sequence<N>());
            }

            // The thread's forms: the frame is its own stack, the cases are at hand
            SGCL_INLINE_HOT void _register(const tracked_ptr<SelectState>& state) noexcept(_nothrow_cases()) {
                auto locals = _prepare(state);
                _push(locals);
            }

            SGCL_INLINE_HOT bool _any_ready() const noexcept {
                return [&]<size_t... Is>(std::index_sequence<Is...>) {
                    return (_ready_case<Is>() || ...);
                }(std::make_index_sequence<N>());
            }

            template<size_t I>
            SGCL_INLINE_HOT bool _ready_case() const noexcept {
                if constexpr (IsOtherwise<Case<I>>) {
                    return false;
                } else {
                    auto& c = std::get<I>(_cases);
                    if (detail::dies_in_sweep(&c.ch())) [[unlikely]] {   // a select a destructor the sweep runs, on a channel that dies with it: its case not ready, nothing of the channel touched (README of core, rule 5)
                        return false;
                    }
                    if constexpr (Case<I>::is_send) {
                        return c.ch()._something_to_send_to();
                    } else {
                        return c.ch()._something_to_receive();
                    }
                }
            }

            // Debug: no channel with a send case and a receive case at once
            template<size_t I>
            SGCL_INLINE_HOT const void* _channel_of() const noexcept {
                if constexpr (IsOtherwise<Case<I>>) {
                    return nullptr;
                } else {
                    return &std::get<I>(_cases).ch();
                }
            }

            template<size_t I>
            SGCL_INLINE_HOT static constexpr bool _is_send() noexcept {
                if constexpr (IsOtherwise<Case<I>>) {
                    return false;
                } else {
                    return Case<I>::is_send;
                }
            }

            bool _one_direction_per_channel() const noexcept {
                return [&]<size_t... Is>(std::index_sequence<Is...>) {
                    const void* channels[N] = {_channel_of<Is>()...};
                    bool sends[N] = {_is_send<Is>()...};
                    for (size_t i = 0; i < N; ++i) {
                        for (size_t j = i + 1; j < N; ++j) {
                            if (channels[i] && channels[i] == channels[j] && sends[i] != sends[j]) {
                                return false;
                            }
                        }
                    }
                    return true;
                }(std::make_index_sequence<N>());
            }

            // After a cancel: the send cases' elements back from their waiters
            SGCL_INLINE_HOT void _take_back() noexcept(_nothrow_cases()) {
                [&]<size_t... Is>(std::index_sequence<Is...>) {
                    (_take_back_one<Is>(), ...);
                }(std::make_index_sequence<N>());
            }

            template<size_t I>
            SGCL_INLINE_HOT void _take_back_one() noexcept(_nothrow_cases()) {
                if constexpr (!IsOtherwise<Case<I>>) {
                    if constexpr (Case<I>::is_send) {
                        auto& c = std::get<I>(_cases);
                        c.value() = std::move(*c.waiter->value);
                        c.waiter = nullptr;
                    }
                }
            }

            // The waiters left dead on their lists, counted there: every
            // case's but the winner's (N: every case's, a registration
            // cancelled to look again). The winner's was taken off its
            // list by the side that served it
            SGCL_INLINE_HOT void _died(size_t winner) noexcept {
                [&]<size_t... Is>(std::index_sequence<Is...>) {
                    (_died_one<Is>(winner), ...);
                }(std::make_index_sequence<N>());
            }

            template<size_t I>
            SGCL_INLINE_HOT void _died_one(size_t winner) noexcept {
                if constexpr (!IsOtherwise<Case<I>>) {
                    if (I != winner) {
                        auto& ch = std::get<I>(_cases).ch();
                        if (detail::dies_in_sweep(&ch)) [[unlikely]] {   // a select a destructor the sweep runs, on a channel that dies with it: its case not ready, nothing of the channel touched (README of core, rule 5)
                            return;
                        }
                        if constexpr (Case<I>::is_send) {
                            ch._senders.died();
                        } else {
                            ch._receivers.died();
                        }
                    }
                }
            }

            // At the end of the program, case I (a delay queue's) served as
            // a closed queue's: what is due now, else nullopt; the queue
            // left open
            template<size_t I>
            void _serve_at_exit() {
                auto& c = std::get<I>(_cases);
                auto& ch = c.ch();
                _result = I;
                if (detail::dies_in_sweep(&ch)) [[unlikely]] {   // as _try: nothing of a dying queue touched
                    c.run(nullopt);
                    return;
                }
                c.run(ch._receive_closed());
            }

            // The case served while the select waited: its body, its index
            SGCL_INLINE_HOT size_t _finish(size_t winner) {
                [&]<size_t... Is>(std::index_sequence<Is...>) {
                    (void)((winner == Is && (_finish_one<Is>(), true)) || ...);   // the switch of _try_at
                }(std::make_index_sequence<N>());
                return winner;
            }

            template<size_t I>
            void _finish_one() {
                if constexpr (!IsOtherwise<Case<I>>) {
                    auto& c = std::get<I>(_cases);
                    auto& w = *c.waiter;
                    if constexpr (!std::is_nothrow_move_constructible_v<typename Case<I>::channel_type::value_type>) {
                        if (w.error) {
                            w.take_error();   // the move of the case's element threw on the side that served it (channel.h: _fail, _refill_from; delay_queue.h: _serve)
                        }
                    }
                    if constexpr (Case<I>::is_send) {
                        c.run(!(w.closed && w.value));   // delivered, unless the channel closed with the element still in hand
                    } else {
                        if (w.value) {
                            c.run(std::move(w.value));
                        } else {
                            c.run(c.ch()._receive_closed());   // woken by the close: what was sent before it, if anything is left
                        }
                    }
                }
            }

            tuple<Cases...> _cases;
            tracked_ptr<SelectState> _state;
            size_t _result = 0;
        };
    }

    // Waits until one case is served, runs its body and gives its index:
    // `co_await async::select(...)` in a task, `async::select(...).wait()`
    // on a thread. The type of the select is unspecified, as std::bind's
    // result is: a program keeps it in auto, carries it out once and names
    // nothing of it
    template<class... Cases>
        requires (detail::SelectCase<Cases> && ...)
    [[nodiscard]] SGCL_INLINE_HOT auto select(Cases... cases) noexcept((std::is_nothrow_move_constructible_v<Cases> && ...)) {
        return detail::Select<Cases...>(std::move(cases)...);
    }
}
