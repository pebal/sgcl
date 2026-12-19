//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/async/operation.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/family.h>
#include <sgcl/async/timer.h>
#include <sgcl/concurrent/queue.h>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // Cancellation, the way Go's context has it, under the names of
    // std::stop_source and std::stop_token: a source requests the stop,
    // the tokens handed down see it. A token is a channel of signals
    // closed when the stop is requested, so that a wait is cancelled the
    // way anything else is waited for: a case of a select
    // (`token.on_stop(f)`), or `co_await token.stopped()`. A deadline is a
    // timer that requests the stop (`source.stop_after(d)`). A source made
    // from a token is a child: it stops when the parent stops, and on its
    // own; the parent knows its children through weak pointers, so a
    // child that is gone costs nothing, and holds the ones waited on
    // (StopState::hold, StopHold), whose waiting tasks may be held by
    // nothing but the stop they wait for. The state is a managed object; a
    // source or a token is one word, copied freely, alive while any copy
    // is or an armed deadline holds it (a stop cancels the deadline).
    namespace detail {
        struct StopDeadline;
        struct StopState;

        // A child's entry on its parent's list, made with the child: weak,
        // so that a child gone costs nothing, and strong while the child is
        // waited on (StopState::hold), since the tasks waiting for its stop
        // may be held by nothing but its channel, and the child by nothing
        // but this entry: a weak entry alone let the collector take them
        // all, and the parent's stop reached nobody (fix-task-group-hang).
        // The first wait sets the strong word and the last one clears it
        // (StopState::hold, release): stores into the entry, no node of the
        // list, which holds its registrations alone
        struct StopEntry {
            weak_ptr<StopState> weak;
            atomic<tracked_ptr<StopState>> strong;
        };

        struct StopState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(StopState) == 936);
                static_assert(alignof(StopState) == 8);
                static_assert(offsetof(StopState, signal) == 0);
                static_assert(offsetof(StopState, parent) == 728);
                static_assert(offsetof(StopState, children_first) == 736);
                static_assert(offsetof(StopState, children) == 768);
                static_assert(offsetof(StopState, entry) == 912);
                static_assert(offsetof(StopState, deadline) == 920);
                static_assert(offsetof(StopState, holds) == 928);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            ChannelState<void> signal{ChannelLinked{}, 0};   // closed: the stop requested (linked by stop_source())
            tracked_ptr<StopState> parent;
            concurrent::queue<tracked_ptr<StopEntry>>::first_node children_first;
            concurrent::queue<tracked_ptr<StopEntry>> children{concurrent::detail::QueueAccess::unlinked<tracked_ptr<StopEntry>>()};
            tracked_ptr<StopEntry> entry;   // this state's entry on its parent's list; null for a root (and a child of a source that died in a sweep)

            // the channel's lists and the children's queue linked to their
            // first nodes: once, by the code that made the state, right
            // after make_tracked (ChannelState::link)
            SGCL_INLINE_HOT void link() noexcept {
                signal.link();
                children.link(children_first);
            }
            atomic<tracked_ptr<StopDeadline>> deadline;  // the earliest deadline armed, if any: cancelled by the stop
            std::atomic<long> holds = {0};               // the waits on this stop (hold), and its children waited on: its entry strong while above zero

            SGCL_INLINE_HOT bool stopped() const noexcept {
                return signal.closed();
            }

            // A wait on the stop (StopHold: stopped()'s awaiter, on_stop()'s
            // case, the channel's waits, a race of with_deadline), which may
            // be held by nothing but this state's channel: the entry strong,
            // and the parent's the same way up the chain, while any wait is
            // on, so that the stop of any source above reaches it. A source
            // with no parent holds nothing (a root's state is its owner's).
            // The first wait counts, then sets the word; the last one counts
            // off, clears the word and looks at the count again, setting the
            // word back when a wait came meanwhile (and clearing it again when
            // that wait ended before the set: unpin): in the single order of
            // these seq_cst operations either the clear comes before the new
            // wait's store, or the look after the clear sees its count, so a
            // counted wait never ends with the word clear, and no word stays
            // set once the waits are over
            SGCL_INLINE_HOT void hold(const tracked_ptr<StopState>& self) noexcept {
                if (entry && holds.fetch_add(1, std::memory_order_seq_cst) == 0) {
                    pin(self);
                    if (parent->entry) {   // a parent with a parent: counted on, up the chain
                        held();
                    }
                }
            }

            SGCL_INLINE_HOT void release() noexcept {
                if (entry && holds.fetch_sub(1, std::memory_order_seq_cst) == 1) {
                    unpin();
                    if (parent->entry) {
                        released();
                    }
                }
            }

            // A store, no look first: after the last wait cleared the word a
            // first wait finds it clear, and a store of the same state over
            // one set back by a racing release changes nothing (a look would
            // cost the hazard pointer's protocol of a tracked load)
            SGCL_INLINE_HOT void pin(const tracked_ptr<StopState>& self) noexcept {
                entry->strong.store(self, std::memory_order_seq_cst);
            }

            // The word cleared after the count reached zero, and set back
            // when a wait counted meanwhile (the state named from this: the
            // caller's handle keeps it, as any operation's does). A word set
            // back is looked after once more: that wait may have ended and
            // cleared the word before this store landed, so a count at zero
            // then clears it again (review M2). It ends on a clear seen with
            // no wait counted after it (a wait counted later sets its own
            // word), or on a set seen with a wait still counted (whose
            // release comes after this set). All seq_cst, as the wait's count
            // and store are: one total order, no fence. The common path, no
            // wait arriving, is one store and one load
            SGCL_INLINE_HOT void unpin() noexcept {
                for (;;) {
                    entry->strong.store(nullptr, std::memory_order_seq_cst);
                    if (holds.load(std::memory_order_seq_cst) == 0) [[likely]] {
                        return;
                    }
                    pin(tracked_ptr<StopState>(this));
                    if (holds.load(std::memory_order_seq_cst) > 0) {
                        return;
                    }
                }
            }

            // The slow halves of the two above, up the chain
            SGCL_API void held() noexcept;
            SGCL_API void released() noexcept;

            // A child's entry put on the list after the entries of children
            // gone are dropped from its head: a live head ends the look and
            // goes back to the tail; a stop that passed the list meanwhile
            // stops it, and the new child
            SGCL_API void add_child(const tracked_ptr<StopState>& child);

            // The stop; `firing` the deadline whose timer calls it (its
            // timer out of the heap already: nothing to cancel)
            SGCL_API void stop(const StopDeadline* firing = nullptr);
        };

        // A source's deadline: the timer that requests the stop, holding
        // this and not the state, which a cancel lets go of, so that a
        // source stopped by hand is not kept by its timer while the
        // cancelled timer waits in its heap for a sweep (Go's cancel()
        // stops the timer of a WithDeadline the same way)
        struct StopDeadline {
            atomic<tracked_ptr<StopState>> state;        // null: cancelled, the timer's call does nothing
            tracked_ptr<Timer> timer;                    // set before the deadline is published in the state
            time_point when;

            SGCL_INLINE_HOT static void fire(void* p) {
                auto d = static_cast<StopDeadline*>(p);
                if (auto s = d->state.load()) {
                    s->stop(d);
                }
            }

            // The timer cancelled (the flag the timer thread looks at, as a
            // won race does in timeout.h: swept with the other cancelled,
            // nothing done on the stop's path but a store), the state let go of
            SGCL_INLINE_HOT void cancel() noexcept {
                state.store(nullptr);
                timer->cancelled.store(true, std::memory_order_release);
                timer_cancelled(*timer);
            }
        };


    }

    namespace detail {
        struct StopAccess;

        // A wait's hold of a stop's state (StopState::hold): taken before
        // the wait registers, let go of when it ends, however it ends: woken
        // (await_resume), served or lost (the case dies with its select),
        // or never resumed (its frame destroyed). A frame the sweep destroys
        // with the state lets go of nothing: the state, and the parent's
        // count, die with it, or the parent's prune or stop passes the
        // entry (README of core, rule 5). Moved with its case; not copied
        // The state is named by a plain pointer: whoever waits keeps it
        // (the awaiter's word, the token beside the select, as a case keeps
        // its channel), and a held state is held by its parent besides
        class StopHold {
        public:
            StopHold() noexcept = default;

            SGCL_INLINE_HOT StopHold(StopHold&& o) noexcept
            : _s(o._s) {
                o._s = nullptr;
            }

            StopHold(const StopHold&) = delete;
            StopHold& operator=(const StopHold&) = delete;
            StopHold& operator=(StopHold&&) = delete;

            SGCL_INLINE_HOT ~StopHold() {
                if (_s && !dies_in_sweep(_s)) [[unlikely]] {   // a destructor the sweep runs: nothing of a state dying with it (README of core, rule 5)
                    _s->release();
                }
            }

            // A state with a parent, not stopped: held until drop
            SGCL_INLINE_HOT void take(const tracked_ptr<StopState>& s) noexcept {
                if (s && s->parent && !s->stopped()) [[unlikely]] {
                    s->hold(s);
                    _s = s.get();
                }
            }

            SGCL_INLINE_HOT void drop() noexcept {
                if (_s) [[unlikely]] {
                    _s->release();
                    _s = nullptr;
                }
            }

        private:
            StopState* _s = nullptr;
        };

        // The case of on_stop(): the channel's case, and the wait's hold for
        // as long as the case lives (in its select, until the select ends)
        template<class Case>
        class StopCase : public Case {
        public:
            SGCL_INLINE_HOT StopCase(Case c, const tracked_ptr<StopState>& s) noexcept(std::is_nothrow_move_constructible_v<Case>)
            : Case(std::move(c)) {
                _hold.take(s);
            }

            StopCase(StopCase&&) = default;

        private:
            StopHold _hold;
        };

        // The awaiter of a receive on a stop's channel (stop_channel's, and
        // stopped()'s): the channel's own, with the wait's hold taken before
        // the registration and let go of when it ends. A null state: a
        // channel closed for good, nothing held
        class StopReceive {
        public:
            SGCL_INLINE_HOT StopReceive(const tracked_ptr<StopState>& s, ChannelState<void>& ch) noexcept
            : _s(s)
            , _op(ch.receive()) {
            }

            SGCL_INLINE_HOT bool await_ready() {
                return _op.await_ready();
            }

            // Let go of here only when the wait did not suspend: once it
            // has, another thread may resume the task, and nothing of this
            // awaiter is touched
            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                _hold.take(_s);
                if (!_op.await_suspend(h)) {
                    _hold.drop();
                    return false;
                }
                return true;
            }

            SGCL_INLINE_HOT bool await_resume() {
                _hold.drop();
                return _op.await_resume();
            }

        private:
            tracked_ptr<StopState> _s;
            decltype(std::declval<ChannelState<void>&>().receive()) _op;
            StopHold _hold;
        };
    }

    // The receiving end of a stop's channel (stop_token::channel): the
    // operations of a receive_channel<void>, and its waits in a task (a
    // receive, a case of a select) hold the source in its parent while they
    // wait, as stopped() and on_stop() do. One word, the stop's state; a handle
    // made from a source dying in the sweep in progress has none, and is a
    // channel closed for good. The conversion to a
    // receive_channel<void> is explicit: waits through that handle are the
    // generic channel's, and hold nothing
    class stop_channel {
    public:
        using families = sgcl::families<family::receiver>;

        using value_type = void;
        using size_type = size_t;

        stop_channel(const stop_channel&) noexcept = default;
        stop_channel(stop_channel&&) noexcept = default;
        stop_channel& operator=(const stop_channel&) noexcept = default;
        stop_channel& operator=(stop_channel&&) noexcept = default;

        // An operation: co_await or wait() gives whether a signal came, which
        // a stop's channel never carries: false, once the stop has come
        SGCL_INLINE_HOT auto receive() const noexcept {
            tracked_ptr<detail::StopState> live = _live();
            return detail::make_operation([s = std::move(live)](auto how) -> decltype(auto) {
                detail::ChannelState<void>& ch = s ? s->signal : detail::closed_signal();
                if constexpr (detail::is_awaited<decltype(how)>) {
                    return detail::StopReceive(s, ch);
                } else {   // a thread's wait holds nothing: its stack keeps the state, which the parent's weak word reaches (as stopped().wait())
                    return ch.receive().wait();
                }
            });
        }

        SGCL_INLINE_HOT bool try_receive() const noexcept {
            return _channel().try_receive();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _channel().closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return 0;
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return 0;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return true;
        }

        // The case of a select, served by the stop: on_stop()'s
        template<class F>
        SGCL_INLINE_HOT auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            using Case = decltype(detail::closed_signal().on_receive(std::move(f)));
            if (!_s || detail::dies_in_sweep(_s.get())) [[unlikely]] {   // no state, or a destructor the sweep runs on a source dying with it: the case of a channel closed for good, nothing held (README of core, rule 5)
                return detail::StopCase<Case>(detail::closed_signal().on_receive(std::move(f)), nullptr);
            }
            return detail::StopCase<Case>(::sgcl::detail::nonnull(_s)->signal.on_receive(std::move(f)), _s);
        }

        // The generic handle of the same channel, for a function that takes
        // one: explicit, since its waits hold nothing (a receive_channel
        // knows no stop), and a task waiting through it on a source that
        // nothing else holds may be collected with the source, its stop
        // never seen
        SGCL_INLINE_HOT explicit operator receive_channel<void>() const noexcept {
            return detail::ChannelAccess::make(tracked_ptr<detail::ChannelState<void>>(&_channel()));
        }

        SGCL_INLINE_HOT friend bool operator==(const stop_channel& a, const stop_channel& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend class stop_token;

        SGCL_INLINE_HOT explicit stop_channel(const tracked_ptr<detail::StopState>& s) noexcept
        : _s(s) {
            (void)detail::closed_signal();   // made outside a sweep: the channel of a handle without a live state
        }

        // The state, or null when there is none or it dies in the sweep in
        // progress (its word not copied then: README of core, rule 5)
        SGCL_INLINE_HOT tracked_ptr<detail::StopState> _live() const noexcept {
            if (!_s || detail::dies_in_sweep(_s.get())) [[unlikely]] {
                return nullptr;
            }
            return _s;
        }

        SGCL_INLINE_HOT detail::ChannelState<void>& _channel() const noexcept {
            if (!_s || detail::dies_in_sweep(_s.get())) [[unlikely]] {
                return detail::closed_signal();
            }
            return ::sgcl::detail::nonnull(_s)->signal;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT stop_channel(sgcl::detail::FromWord, const tracked_ptr<detail::StopState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StopState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StopState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::StopState> _s;
    };

    class stop_token {
    public:
        stop_token() noexcept = default;

        SGCL_INLINE_HOT bool stop_requested() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a source that dies with it: stopped, as its close says, nothing read (README of core, rule 5)
                return true;
            }
            return _s && ::sgcl::detail::nonnull(_s)->stopped();
        }

        SGCL_INLINE_HOT bool stop_possible() const noexcept {
            return (bool)_s;
        }

        // The channel closed by the stop, from its receiving end: a case
        // of a select, or a wait, that holds the source while it waits
        // (stop_channel); a handle to the stop's state, which it keeps.
        // Receive-only: a close of it would read as a stop that stopped
        // neither the children nor the deadline, and a send would wake a
        // task in stopped() with no stop
        SGCL_INLINE_HOT stop_channel channel() const noexcept {
            assert(_s && "an empty stop_token has no channel: stop_possible() says");
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a source that dies with it: a channel closed for good, as the stop closes this one; the state's word not copied (README of core, rule 5)
                return stop_channel(nullptr);
            }
            return stop_channel(_s);
        }

        // The case of a select served by the stop: `token.on_stop([&] { running = false; })`
        template<class F>
        SGCL_INLINE_HOT auto on_stop(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            assert(_s && "an empty stop_token has no case: stop_possible() says");
            using Case = decltype(::sgcl::detail::nonnull(_s)->signal.on_receive(std::move(f)));
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a source that dies with it: no hold (the select's case serves it as a closed channel's, README of core, rule 5)
                return detail::StopCase<Case>(::sgcl::detail::nonnull(_s)->signal.on_receive(std::move(f)), nullptr);
            }
            return detail::StopCase<Case>(::sgcl::detail::nonnull(_s)->signal.on_receive(std::move(f)), _s);
        }

        // Waits for the stop, and gives nothing: `co_await token.stopped()`
        // in a task, `token.stopped().wait()` on a thread
        SGCL_INLINE_HOT auto stopped() const noexcept {
            assert(_s && "an empty stop_token has nothing to await: stop_possible() says");
            // A destructor the sweep runs, on a source that dies with it: the
            // state's word not copied (a copy of a pointer to a dying object
            // is a store of its state), and the wait over at once, as after
            // the stop (README of core, rule 5); such an operation is only
            // waited for, a destructor cannot co_await
            tracked_ptr<detail::StopState> live = detail::dies_in_sweep(_s.get()) ? nullptr : _s;
            return detail::make_operation([s = std::move(live)](auto how) -> decltype(auto) {
                if constexpr (detail::is_awaited<decltype(how)>) {
                    return stop_wait(s, s->signal);
                } else {
                    if (s) {
                        (void)s->signal.receive().wait();
                    }
                }
            });
        }

    private:
        // The awaitable of stopped(): the channel's receive with its hold
        // (detail::StopReceive), with nothing given back (a receive of a
        // closed channel of signals is false, which says nothing here)
        class stop_wait : private detail::StopReceive {
        public:
            using detail::StopReceive::StopReceive;
            using detail::StopReceive::await_ready;
            using detail::StopReceive::await_suspend;

            SGCL_INLINE_HOT void await_resume() {
                (void)detail::StopReceive::await_resume();
            }
        };

    public:

        SGCL_INLINE_HOT friend bool operator==(const stop_token& a, const stop_token& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend class stop_source;
        friend struct detail::StopAccess;

        SGCL_INLINE_HOT explicit stop_token(const tracked_ptr<detail::StopState>& s) noexcept
        : _s(s) {
        }

        tracked_ptr<detail::StopState> _s;
    };

    class stop_source {
    public:
        using families = sgcl::families<family::stoppable_source>;

        SGCL_INLINE_HOT stop_source() noexcept
        : _s(make_tracked<detail::StopState>()) {
            ::sgcl::detail::nonnull(_s)->link();   // before the state is given to anyone
            (void)detail::closed_signal();   // made outside a sweep: the channel a dying source's token gives
        }

        // A child of the source the token belongs to: stopped with it
        SGCL_API explicit stop_source(const stop_token& parent);

        SGCL_INLINE_HOT stop_token token() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a source that dies with it: an empty token, the state's word not copied (README of core, rule 5)
                return stop_token();
            }
            return stop_token(_s);
        }

        SGCL_INLINE_HOT bool stop_requested() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a source that dies with it: stopped, nothing read (README of core, rule 5)
                return true;
            }
            return ::sgcl::detail::nonnull(_s)->stopped();
        }

        // The stop: the token's channel closed, every waiter woken, the children stopped
        SGCL_INLINE_HOT void request_stop() {
            ::sgcl::detail::nonnull(_s)->stop();
        }

        // The stop requested after d, by a timer (a deadline): the same
        // stop as request_stop, from the timer's thread, the channel
        // closed and the children stopped in one step. The stop, by hand
        // or by the parent's, cancels the timer; a d that reaches the end
        // of time (duration::max()) arms nothing, and a later deadline
        // beside an earlier one neither: the earliest stops first
        SGCL_INLINE_HOT void stop_after(duration d) {
            _arm(clock::now() + d);   // saturated: a span past the end of time is time_point::max()
        }

        // The same at a point of the module's clock
        SGCL_INLINE_HOT void stop_at(time_point when) {
            _arm(when);
        }

    private:
        // The deadline armed and published in the state, unless an earlier
        // one is there; the one it replaces cancelled. A stop that looked at
        // the state before the publication is seen by the look after it
        // (the fences of StopState::stop and of this): the deadline taken
        // back and cancelled, never left armed behind a stop
        SGCL_API void _arm(time_point when);

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT stop_source(sgcl::detail::FromWord, const tracked_ptr<detail::StopState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StopState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StopState>& _handle_word() const noexcept {
            return _s;
        }

        friend struct detail::StopAccess;

        tracked_ptr<detail::StopState> _s;
    };

    namespace detail {
        // The state behind a token, for the module's own waits that look
        // at the deadline before they start (rate_limiter.h)
        struct StopAccess {
            // The earliest deadline armed on the token's source or on any
            // source above it, time_point::max() when there is none (or the
            // token is empty); a deadline that fired or was cancelled has
            // left its state already
            SGCL_API static time_point deadline(const stop_token& t) noexcept;

            // The state of a source, and of a token, for the module's own
            // waits that hold it (StopHold: timeout.h, with_deadline)
            SGCL_INLINE_HOT static const tracked_ptr<StopState>& state(const stop_source& s) noexcept {
                return s._s;
            }

            SGCL_INLINE_HOT static const tracked_ptr<StopState>& state(const stop_token& t) noexcept {
                return t._s;
            }
        };

        // The channel's close stops the source too (DESIGN 997): a library
        // task that serves a channel and waits on the source's token ends
        // at once when the program closes the channel (io::watch). Once a
        // channel, before the channel is published to another thread or
        // task: the caller's rule (builds with assertions assert only that
        // the link is made once, not when); the channel's state holds the
        // source's state from then on
        template<class T>
        SGCL_INLINE_HOT void stop_on_close(const channel<T>& ch, const stop_source& s) noexcept {
            ::sgcl::detail::nonnull(ChannelAccess::state(ch))->_link_on_close(StopAccess::state(s));
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::stop_token) == 8);
    static_assert(alignof(sgcl::async::stop_token) == 8);
    static_assert(sizeof(sgcl::async::stop_source) == 8);
    static_assert(alignof(sgcl::async::stop_source) == 8);
    static_assert(sizeof(sgcl::async::stop_channel) == 8);
    static_assert(alignof(sgcl::async::stop_channel) == 8);
}
#endif
// ABI layout end
