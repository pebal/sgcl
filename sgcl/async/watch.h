//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/operation.h>
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A cell with the latest value, tokio's sync::watch: a send replaces
    // the value, every receiver reads the newest one without a lock and
    // waits for the next change. A broadcast hands every value to every
    // subscription and keeps a ring; here only the newest counts, a
    // receiver that is slow skips the versions between and never the last.
    //
    // How it is made: one atomic word, the current cell, a managed object
    // with the value and its version. A send makes the next cell and puts
    // it in with one compare-exchange (one store when nobody else sends);
    // a reader loads the word and reads the value in it, which nobody ever
    // writes again, so an old value read by a task while a sender replaces
    // it stays alive as long as the task holds it (the collector: no
    // reclamation scheme, no lock). The close is a cell too, one that names
    // the last value, so that a send and the close are ordered by the same
    // word and nothing lands after the close.
    //
    // A receiver is a cursor: the state's word, the version it has seen and
    // the value of that version, which it read last. Beside the cell the
    // state keeps the current version in a plain word, moved up after each
    // compare-exchange: a receiver's load looks at that word and reads the
    // cell (a load of a tracked word, under its hazard) only when it moved,
    // so a hot read of an unchanged value is one load.
    //
    // One that finds nothing newer waits on a round: a stack of waits with
    // the version its waiters have seen, put in the state's slot by the
    // first receiver that waits for that version and closed by the first
    // send of a later one, or by the close, which take it out of the slot.
    // A wait is a node of 32 bytes on the round's stack, and the round,
    // small, is shared by every receiver waiting for its version (a channel
    // of signals per round was 704 bytes and 90 ns to make, most of a
    // change's cost); a select case waits on a channel the round makes for
    // its cases and closes with itself.
    // The receiver looks at the version once more after it has the round,
    // the sender at the slot after its compare-exchange (both sequentially
    // consistent): one of the two sees the other. A round of an earlier
    // version than the receiver's is not waited on: a send of a version the
    // receiver has seen may be about to close it (its compare-exchange done,
    // its look at the slot not yet), so the receiver puts a round of its own
    // version in its place and closes the old one for its waiters, who have
    // a change; a sender leaves a round of its own version or a later one,
    // whose waiters have seen what it sends (broadcast.h's rounds, the same
    // way). A send nobody waits for costs its cell, the compare-exchange and
    // one load.
    namespace detail {
        // A cell: the version and whether it is the close
        struct WatchCell {
            SGCL_INLINE_HOT explicit WatchCell(uint64_t version, bool closed = false) noexcept
            : version(version)
            , closed(closed) {
            }

            uint64_t version;
            const bool closed;
        };

        template<class T>
        struct WatchValue : WatchCell {
            template<class... A>
            SGCL_INLINE_HOT explicit WatchValue(uint64_t version, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
            : WatchCell(version)
            , value(std::forward<A>(a)...) {
            }

            T value;
        };

        // The close: the version of the last value, and the last value
        template<class T>
        struct WatchClosed : WatchCell {
            SGCL_INLINE_HOT WatchClosed(uint64_t version, tracked_ptr<WatchValue<T>> last) noexcept
            : WatchCell(version, true)
            , last(std::move(last)) {
            }

            tracked_ptr<WatchValue<T>> last;
        };

        // A wait on a round: a task's frame, or a thread's park word, and
        // the link of the round's list; a managed object of 32 bytes (a
        // frame is a managed buffer, which no tracked pointer may address
        // into, so the node cannot lie in the awaiter)
        struct WatchWaiter {
            tracked_ptr<FrameWord> frame;          // a task's, handed to the scheduler by the close
            std::atomic<uint32_t> park = {0};      // a thread's: 1 = woken
            tracked_ptr<WatchWaiter> next;
        };

        // The receivers waiting for a version past `version`: a stack of
        // their waits, closed by the first send of a later version or by the
        // close of the watch (an exchange of the head for the round's own
        // mark, after which no wait goes on it), every wait on it woken by
        // that one close; and the channel of the select cases waiting on it,
        // made by the first of them and closed with the round
        struct WatchRound {
            SGCL_INLINE_HOT explicit WatchRound(uint64_t version) noexcept
            : version(version) {
            }

            SGCL_INLINE_HOT bool closed() const noexcept {
                return waiters.load(std::memory_order_acquire).get() == &mark;
            }

            // A wait put on the round: false when the round is closed (the
            // change it waits for is there). Nothing of the waiter is read
            // past the push: a close may wake it at once
            SGCL_INLINE_HOT bool push(const tracked_ptr<WatchWaiter>& w) noexcept {
                tracked_ptr<WatchWaiter> head = waiters.load(std::memory_order_acquire);
                for (;;) {
                    if (head.get() == &mark) {
                        return false;
                    }
                    w->next = head;
                    if (waiters.compare_exchange_weak(head, w, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        return true;
                    }
                }
            }

            // Every wait woken, the tasks handed to the scheduler together;
            // a waiter's link read before its wake, and the select cases'
            // channel closed after
            SGCL_API void close();

            // The channel of the select cases on the round: made by the first
            // case, and closed by it when the round closed meanwhile
            SGCL_API ChannelState<void>& case_channel();

            // close()'s end: the select cases' channel closed, after a
            // fence (also when the tasks' hand-over threw: DESIGN 1119)
            SGCL_API void _close_cases();

            const uint64_t version;
            WatchWaiter mark;                                 // the head of a closed round
            atomic<tracked_ptr<WatchWaiter>> waiters;
            atomic<tracked_ptr<ChannelState<void>>> cases;
        };

        SGCL_INLINE_HOT tracked_ptr<WatchRound> make_watch_round(uint64_t version) {
            return make_tracked<WatchRound>(version);
        }

        // What a watch keeps for a library task that serves it (DESIGN
        // 1034, io::watch_text_files): a stop source's state (stop_token.h's
        // StopAccess::state), stopped by the watch's close() and by this
        // object's end, which comes when the watch's state is let go of by
        // every holder (the task holding both weakly) and the collector
        // sweeps them; a class of the library derives it with what its task
        // reads only while the program holds the watch (a callback of the
        // program's, so that a cycle through it is collected). Its target
        // is a source's state that the task's own source keeps alive (a
        // child's parent), so it is alive in the sweep whenever the task is
        struct WatchLink {
            explicit WatchLink(tracked_ptr<void> stop_state) noexcept
            : stop(std::move(stop_state)) {
            }

            WatchLink(const WatchLink&) = delete;
            WatchLink& operator=(const WatchLink&) = delete;

            // Run by the sweep (RULES 3.8): the stop's state read through
            // if_alive() (README of core, rule 5), null when it dies in the
            // same sweep, whose stop then has nothing left to wake; its stop
            // starts with the dying-state test
            SGCL_API ~WatchLink();

            tracked_ptr<void> stop;
        };

        template<class T>
        struct WatchState {
            using Value = WatchValue<T>;
            using Closed = WatchClosed<T>;

            SGCL_INLINE_HOT explicit WatchState(tracked_ptr<WatchCell> first)
            : current(std::move(first)) {
                ready.close();
            }

            // The value a cell holds or names (the close's last one)
            SGCL_INLINE_HOT static Value* value_of(WatchCell* c) noexcept {
                return c->closed ? static_cast<Closed*>(c)->last.get() : static_cast<Value*>(c);
            }

            // The next cell in place of the current one, unless that is the
            // close; the round woken
            bool publish(const tracked_ptr<Value>& next) {
                tracked_ptr<WatchCell> old = current.load(std::memory_order_acquire);
                detail::Backoff<> backoff;
                for (;;) {
                    if (old->closed) {
                        return false;
                    }
                    next->version = old->version + 1;   // not shared yet: the compare-exchange publishes it
                    if (current.compare_exchange_strong(old, next, std::memory_order_seq_cst, std::memory_order_acquire)) {
                        published(next->version);
                        wake(next->version);
                        return true;
                    }
                    backoff();
                }
            }

            // The version word moved up to v: never down, so that senders
            // whose stores cross leave it at the newest
            SGCL_INLINE_HOT void published(uint64_t v) noexcept {
                uint64_t now = version.load(std::memory_order_relaxed);
                while (now < v && !version.compare_exchange_weak(now, v, std::memory_order_release, std::memory_order_relaxed)) {
                }
            }

            // After a change of the cell to version `published`: the round
            // of an earlier version, if receivers wait on it, taken out and
            // closed (every waiter of it woken). A round of this version or a
            // later one is left: its receivers have seen this version. The
            // close (published: the most there is) takes any round
            void wake(uint64_t published) {
                std::atomic_thread_fence(std::memory_order_seq_cst);   // the cell's change before the look at the slot (the receiver: the slot before the look at the cell)
                tracked_ptr<WatchRound> r = round.load(std::memory_order_seq_cst);
                while (r && r->version < published) {
                    if (round.compare_exchange_strong(r, nullptr, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                        r->close();
                        return;
                    }
                }
            }

            atomic<tracked_ptr<WatchCell>> current;
            std::atomic<uint64_t> version = {0};             // the current cell's version, after it: a receiver's look at its cached value without the cell's load
            atomic<tracked_ptr<WatchRound>> round;   // the receivers waiting for the next change, if any
            ChannelState<void> ready;                        // closed at birth: the channel of a select case served at once
            tracked_ptr<WatchLink> on_end;                   // what the watch keeps for a library task that serves it (WatchAccess::link_on_end), or null; written once before publication
        };

        struct WatchAccess;
        struct WatchMade {};   // the tag of a handle's constructor from a state
    }

    template<class T>
    class watch {
        using State = detail::WatchState<T>;
        using Cell = detail::WatchCell;
        using Value = detail::WatchValue<T>;
        using Closed = detail::WatchClosed<T>;

    public:
        using value_type = T;
        // A value read: it stays as it was, and alive, whatever is sent after
        using snapshot = tracked_ptr<const T>;
        class receiver;

        // The first value, version 0: T(), or the value given, or one made in place
        SGCL_INLINE_HOT watch()
        : watch(std::in_place) {
        }

        SGCL_INLINE_HOT explicit watch(const T& value)
        : watch(std::in_place, value) {
        }

        SGCL_INLINE_HOT explicit watch(T&& value)
        : watch(std::in_place, std::move(value)) {
        }

        template<class... A>
        SGCL_INLINE_HOT explicit watch(std::in_place_t, A&&... a)
        : _s(make_tracked<State>(tracked_ptr<Cell>(make_tracked<Value>(uint64_t(0), std::forward<A>(a)...)))) {
            (void)detail::closed_signal();   // made outside a sweep: the case of a receiver subscribed to a dying watch
        }

        watch(const watch&) noexcept = default;
        watch(watch&&) noexcept = default;
        watch& operator=(const watch&) noexcept = default;
        watch& operator=(watch&&) noexcept = default;

        // Replaces the value: the next version, and every receiver that
        // waits woken. False, and nothing stored, once the watch is closed
        SGCL_INLINE_HOT bool send(const T& value) const {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a watch that dies with it: false, as on a closed watch, nothing read (README of core, rule 5)
                return false;
            }
            if (_closed()) {
                return false;
            }
            return ::sgcl::detail::nonnull(_s)->publish(make_tracked<Value>(uint64_t(0), value));
        }

        SGCL_INLINE_HOT bool send(T&& value) const {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a watch that dies with it: false, as on a closed watch, nothing read (README of core, rule 5)
                return false;
            }
            if (_closed()) {
                return false;
            }
            return ::sgcl::detail::nonnull(_s)->publish(make_tracked<Value>(uint64_t(0), std::move(value)));
        }

        // A change of the current value: f gets a copy of it, which is
        // published as the next version. An f that returns a bool says with
        // false that it changed nothing: nothing is published. f may be
        // called again, on a fresh copy, when another send came first.
        // True when a version was published; false when f said no change
        // or the watch is closed
        template<class F>
        bool update(F f) const {
            static_assert(std::is_copy_constructible_v<T>, "update copies the value");
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return false;
            }
            tracked_ptr<Cell> old = ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire);
            detail::Backoff<> backoff;
            for (;;) {
                if (old->closed) {
                    return false;
                }
                tracked_ptr<Value> next = make_tracked<Value>(old->version + 1, static_cast<const Value*>(old.get())->value);
                if constexpr (std::is_same_v<std::invoke_result_t<F&, T&>, bool>) {
                    if (!f(next->value)) {
                        return false;
                    }
                } else {
                    f(next->value);
                }
                if (::sgcl::detail::nonnull(_s)->current.compare_exchange_strong(old, next, std::memory_order_seq_cst, std::memory_order_acquire)) {
                    ::sgcl::detail::nonnull(_s)->published(next->version);
                    ::sgcl::detail::nonnull(_s)->wake(next->version);
                    return true;
                }
                backoff();
            }
        }

        // The newest value
        SGCL_INLINE_HOT snapshot load() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return snapshot();
            }
            tracked_ptr<Cell> c = ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire);
            return snapshot(&State::value_of(c.get())->value);
        }

        // The number of versions sent after the first: 0 for the first value
        SGCL_INLINE_HOT uint64_t version() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire)->version;
        }

        // A receiver that has seen the current version: its changed() waits
        // for the next one
        SGCL_INLINE_HOT receiver subscribe() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a watch that dies with it: an empty receiver, which answers as a closed watch's, the state's word not copied (README of core, rule 5)
                return receiver(nullptr);
            }
            return receiver(_s);
        }

        // No more sends: every later send gives false, every receiver that
        // has seen the last value gets false from changed(). The last value
        // stays readable. A wake that cannot start the workers
        // (std::system_error) is rethrown after the close is done (every
        // waiter queued for the workers' next start)
        void close() const {
            if (detail::dies_in_sweep(_s.get())) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            tracked_ptr<Cell> old = ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire);
            tracked_ptr<Closed> tomb;
            for (;;) {
                if (old->closed) {
                    return;
                }
                tracked_ptr<Value> last = static_pointer_cast<Value>(old);
                if (!tomb) {
                    tomb = make_tracked<Closed>(old->version, last);
                } else {
                    tomb->version = old->version;
                    tomb->last = last;
                }
                if (::sgcl::detail::nonnull(_s)->current.compare_exchange_strong(old, tomb, std::memory_order_seq_cst, std::memory_order_acquire)) {
                    // as the channel's close: a wake or a stop that cannot
                    // start the workers (std::system_error) ends neither the
                    // other (each task queued runs at the workers' next
                    // start); the first error is rethrown after both. The
                    // stop is this closer's alone (a later close returns at
                    // the tomb), so a wake's throw before it left the task
                    // serving the watch running (DESIGN 1034, review D4)
                    std::exception_ptr failed;
                    try {
                        ::sgcl::detail::nonnull(_s)->wake(UINT64_MAX);
                    } catch (...) {
                        failed = std::current_exception();
                    }
                    if (detail::WatchLink* link = _s->on_end.get()) [[unlikely]] {   // a task serving the watch (WatchAccess::link_on_end): its stop, once, by the closer whose exchange put the tomb in
                        try {
                            detail::stop_linked(link->stop.get());
                        } catch (...) {
                            if (!failed) {
                                failed = std::current_exception();
                            }
                        }
                    }
                    if (failed) [[unlikely]] {
                        std::rethrow_exception(failed);
                    }
                    return;
                }
            }
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return true;
            }
            return _closed();
        }

        // The same cell: the same state
        SGCL_INLINE_HOT friend bool operator==(const watch& a, const watch& b) noexcept {
            return a._s == b._s;
        }

        // The receiving side: a cursor over the cell, the version it has
        // seen. Copied, an independent cursor at the same place. Read by one
        // task or thread at a time
        class receiver {
        public:
            receiver(const receiver&) noexcept = default;
            receiver(receiver&&) noexcept = default;
            receiver& operator=(const receiver&) noexcept = default;
            receiver& operator=(receiver&&) noexcept = default;

            // The newest value, marked seen: the receiver's own snapshot of
            // it, which the next load or changed() of this receiver replaces
            // (a copy keeps it). The receiver keeps the value it read last,
            // of the version it has seen, and reads the cell again only when
            // the state's version word has moved: a read of an unchanged
            // value is one load of that word, beside the receiver's own word
            // read once and the sweep's count
            SGCL_INLINE_HOT const snapshot& load() noexcept {
                State* s = ::sgcl::detail::load_plain(_s);   // the receiver's own word, read once: a receiver is read by one task or thread at a time, and only its constructors and assignments write the word
                if (!s || detail::dies_in_sweep(s)) [[unlikely]] {   // empty (subscribed to a dying watch), or a destructor the sweep runs on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                    return _cache;
                }
                if (s->version.load(std::memory_order_relaxed) > _seen) [[unlikely]] {
                    _refill();   // relaxed above: what is read is the receiver's own cache, or the cell under its hazard here
                }
                return _cache;
            }

            // Whether a version newer than the one seen is there
            SGCL_INLINE_HOT bool has_changed() const noexcept {
                if (_gone()) [[unlikely]] {   // empty (subscribed to a dying watch), or a destructor the sweep runs on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                    return false;
                }
                return ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire)->version != _seen;
            }

            // The version seen
            SGCL_INLINE_HOT uint64_t version() const noexcept {
                return _seen;
            }

            // Whether the watch is closed (its last value is still read)
            SGCL_INLINE_HOT bool closed() const noexcept {
                if (_gone()) [[unlikely]] {   // empty (subscribed to a dying watch), or a destructor the sweep runs on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                    return true;
                }
                return ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire)->closed;
            }

            class changed_op;

            // Waits for a version newer than the one seen: true, and the
            // newest marked seen; false when the watch is closed and nothing
            // newer came. An operation: `co_await r.changed()` in a task,
            // `r.changed().wait()` on a thread
            SGCL_INLINE_HOT auto changed() noexcept {
                return detail::either([this] { return changed_op(*this); }, [this] { return _wait(); });
            }

            // The awaiter of `co_await r.changed()`
            class changed_op {
            public:
                SGCL_INLINE_HOT bool await_ready() {
                    if (_r->_look() != Look::nothing) {
                        return true;
                    }
                    _round = _r->_round();
                    return !_round;
                }

                template<class P>
                SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                    tracked_ptr<detail::WatchWaiter> me = make_tracked<detail::WatchWaiter>();
                    me->frame = detail::frame_of(h);
                    if (_round->push(me)) {
                        return true;   // nothing of this awaiter touched past the push
                    }
                    me->frame = nullptr;
                    return false;      // closed meanwhile: the change is there
                }

                SGCL_INLINE_HOT bool await_resume() {
                    return _r->_take();
                }

            private:
                friend class receiver;

                SGCL_INLINE_HOT explicit changed_op(receiver& r) noexcept
                : _r(&r) {
                }

                receiver* _r;
                tracked_ptr<detail::WatchRound> _round;   // the round lives while the wait does
            };

            // A case of a select (select.h): served by a change, and f()
            // called after the newest is marked seen; an f that takes a bool
            // is also called on the close, with false. Built over the round's
            // channel, or over one closed at birth when a change is there
            // already (it is taken when the case is served, not when it is
            // made: another case may win)
            template<class F>
            auto on_changed(F f) {
                const bool gone = _gone();   // empty, or a destructor the sweep runs on a watch that dies with it: the case over the library's channel closed for good, served at once with no change; nothing of the watch read (README of core, rule 5)
                tracked_ptr<detail::WatchRound> r = gone ? nullptr : _round();
                auto body = [this, f = std::move(f)]() mutable {
                    bool changed = !_gone() && _take();
                    if constexpr (std::is_invocable_v<F&, bool>) {
                        f(changed);
                    } else if (changed) {
                        f();
                    }
                };
                return changed_case<decltype(body)>(r ? r->case_channel() : gone ? detail::closed_signal() : ::sgcl::detail::nonnull(_s)->ready, r, std::move(body));
            }

            template<class F>
            class changed_case
            : public decltype(std::declval<detail::ChannelState<void>&>().on_receive(std::declval<F>())) {
                using Base = decltype(std::declval<detail::ChannelState<void>&>().on_receive(std::declval<F>()));

            private:
                friend class receiver;   // on_changed makes it: a constructor from internal state (RULES §4 "Types")

                // `keep` kept by a copy: a tracked_ptr's move is a copy, so
                // const& and the copy into _keep are one construction where by
                // value and a move are two (RULES §4 "Parameters", DESIGN 219)
                SGCL_INLINE_HOT changed_case(detail::ChannelState<void>& ch, const tracked_ptr<detail::WatchRound>& keep, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
                : Base(ch.on_receive(std::move(f)))
                , _keep(keep) {
                }

                tracked_ptr<detail::WatchRound> _keep;   // the round lives while the case does
            };

        private:
            friend class watch;

            enum class Look { nothing, changed, closed };

            // A receiver at the cell's current version, its value read
            // Empty: subscribed to a watch that died in the sweep (subscribe):
            // closed, with no change, its first snapshot empty
            SGCL_INLINE_HOT explicit receiver(std::nullptr_t) noexcept {
            }

            // Empty, or on a state that dies in the sweep in progress
            SGCL_INLINE_HOT bool _gone() const noexcept {
                return !_s || detail::dies_in_sweep(_s.get());
            }

            SGCL_INLINE_HOT explicit receiver(const tracked_ptr<State>& s) noexcept
            : _s(s) {
                if (_gone()) [[unlikely]] {   // empty (subscribed to a dying watch), or a destructor the sweep runs on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                    return;
                }
                _refill();
            }

            SGCL_INLINE_HOT Look _look() const noexcept {
                if (!_s) [[unlikely]] {   // empty: closed, with no change
                    return Look::closed;
                }
                tracked_ptr<Cell> c = ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_seq_cst);
                if (c->version != _seen) {
                    return Look::changed;
                }
                return c->closed ? Look::closed : Look::nothing;
            }

            // After a wait (or a look that found something): the newest
            // marked seen, and whether it is newer than what was seen
            SGCL_INLINE_HOT bool _take() noexcept {
                if (!_s) [[unlikely]] {   // empty: no change
                    return false;
                }
                const uint64_t seen = _seen;
                _refill();   // the cell read here anyway: the cache brought up to it, the newest marked seen (the version word may lag behind a send in flight)
                return _seen != seen;   // false: the close, with nothing newer
            }

            // The round to wait on, or nothing when a change or the close is
            // there already: the round in the slot when it is of the version
            // seen, else a new one in its place (a round of an earlier
            // version may be closed any moment by the send of a version this
            // receiver has seen: closed here, for its waiters, who have a
            // change), then the look at the cell again (the sender: the cell,
            // then the slot)
            tracked_ptr<detail::WatchRound> _round() {
                if (_look() != Look::nothing) {
                    return nullptr;
                }
                tracked_ptr<detail::WatchRound> r = ::sgcl::detail::nonnull(_s)->round.load(std::memory_order_seq_cst);
                tracked_ptr<detail::WatchRound> fresh;   // made once: a lost exchange keeps it for the next try
                while (!r || r->version < _seen) {
                    if (!fresh) {
                        fresh = detail::make_watch_round(_seen);
                    }
                    if (::sgcl::detail::nonnull(_s)->round.compare_exchange_strong(r, fresh, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                        if (r) {
                            r->close();
                        }
                        r = std::move(fresh);
                        break;
                    }
                }
                std::atomic_thread_fence(std::memory_order_seq_cst);   // the slot before the look at the cell (the sender: the cell before the slot)
                if (_look() != Look::nothing) {
                    return nullptr;
                }
                return r;
            }

            // The blocking form of changed()
            bool _wait() {
                assert(!detail::on_worker() && "wait() blocks the worker: co_await changed() from a task");
                if (_gone()) [[unlikely]] {   // empty (subscribed to a dying watch), or a destructor the sweep runs on a state that dies with it: false at once, as on a closed watch with no change, nothing read (README of core, rule 5)
                    return false;
                }
                for (;;) {
                    tracked_ptr<detail::WatchRound> r = _round();
                    if (!r) {
                        return _take();
                    }
                    tracked_ptr<detail::WatchWaiter> me = make_tracked<detail::WatchWaiter>();
                    if (r->push(me)) {
                        sgcl::detail::parked([&] { me->park.wait(0, std::memory_order_acquire); });
                    }
                }
            }

            void _refill() noexcept {
                tracked_ptr<Cell> c = ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire);
                _seen = c->version;
                _cache = snapshot(&State::value_of(c.get())->value);
            }

            tracked_ptr<State> _s;
            uint64_t _seen = 0;   // the version seen, which is the version of _cache: every read of the cell marks what it read seen
            snapshot _cache;      // the value read last
        };

    private:
        friend struct detail::WatchAccess;

        // A handle of a state the module's own code holds (WatchAccess)
        SGCL_INLINE_HOT watch(detail::WatchMade, tracked_ptr<State> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT bool _closed() const noexcept {
            return ::sgcl::detail::nonnull(_s)->current.load(std::memory_order_acquire)->closed;
        }

        tracked_ptr<State> _s;
    };

    namespace detail {
        // The state of a watch for a library task that serves one
        // (io::watch_text_files): held weakly, so that a watch the program
        // lets go of is collected, and made a handle again for each send
        struct WatchAccess {
            template<class T>
            SGCL_INLINE_HOT static const tracked_ptr<WatchState<T>>& state(const watch<T>& w) noexcept {
                return w._s;
            }

            template<class T>
            SGCL_INLINE_HOT static watch<T> make(tracked_ptr<WatchState<T>> s) noexcept {
                return watch<T>(WatchMade{}, std::move(s));
            }

            // The link kept by the watch (WatchLink): its stop requested by
            // close() and at the link's end. Once a watch, before it is
            // published to another thread or task: the caller's rule (builds
            // with assertions assert only that the link is made once, not
            // when)
            template<class T>
            SGCL_INLINE_HOT static void link_on_end(const watch<T>& w, const tracked_ptr<WatchLink>& link) noexcept {
                assert(!w._s->on_end && "sgcl: a watch linked twice (WatchAccess::link_on_end): the link is set once, before the watch is published");
                w._s->on_end = link;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::watch<int>) == 8);
    static_assert(alignof(sgcl::async::watch<int>) == 8);
}
#endif
// ABI layout end
