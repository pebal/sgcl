//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/operation.h>
#include <sgcl/async/family.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/park.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <thread>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A broadcast channel: every subscriber receives every value sent
    // (tokio's broadcast, Kotlin's SharedFlow; an event bus). A channel
    // hands each element to one receiver; here `b.send(v)` goes to every
    // `subscription` alive, each reading at its own pace from one ring
    // shared by all: the sender's position and a cursor per subscription.
    // A subscription made later starts at the position of its making and
    // sees what is sent from then on. The ring holds `capacity` values
    // (rounded up to a power of two): a subscription that falls further
    // behind loses the oldest, its next receive is the oldest still
    // there, and `lagged()` says how many were lost before it (tokio's
    // Lagged(n), as a count beside the value). A value stays in the ring
    // until every subscription alive at its send has passed it (a
    // `tracked_ptr` value is held exactly that long), or until it is
    // lapped; a subscription dropped stops receiving and counts itself
    // off the values it has not passed. `close()` ends every
    // subscription: what was sent is still received, then nothing. A
    // subscription is received from the three ways of the module: a
    // thread blocks (`s.receive()`), a task `co_await s.receive()`s,
    // a select takes `s.on_receive(f)` as a case; a send never waits.
    //
    // How it is made: one word holds the positions reserved so far and
    // the number of subscriptions, together, so that a send takes the
    // next position and the count of the subscriptions that will read it
    // in one compare-exchange of that word, and a subscription takes its
    // cursor and counts itself in with another: the count on a value is
    // exact, and the value's node lets the value go when it reaches
    // zero. The slots of
    // the ring hold the values' nodes by atomic tracked pointers: a
    // reader loads the node, copies the value out of it and counts
    // itself off, and a sender overwriting the slot meanwhile frees
    // nothing (the node is the collector's when nothing holds it), which
    // is what lets readers read a slot no lock protects. Senders publish
    // in order: a second word counts the positions committed, advanced
    // by whichever sender finds the next slot stored (a sender that
    // stored ahead of a slower one leaves its commit to that one), so
    // that a reader waits for a position by its commit alone. A receive
    // that waits registers in its subscription's own record (Sub: the
    // position it waits for, its task's frame or its thread's park word),
    // and the sender that commits past the position claims the record:
    // the tasks it claimed are handed to the scheduler together at the
    // end of the walk, and the threads it claimed are linked into a chain
    // of which it wakes the heads of up to four parts, each thread woken
    // waking half of the part it was given, again and again (_wake,
    // _wake_threads, subscription::_pass_wakes);
    // nothing is allocated per wait. A select case, which waits on
    // channels, waits on a round instead: a channel of signals made by
    // the first case to wait for a
    // position and closed by the commit past it. The value is taken after
    // the wake. A send costs the node's allocation, a few atomic
    // operations and, when someone waits, the walk of the subscriptions.
    template<class T>
    class broadcast {
        static_assert(std::is_copy_constructible_v<T>, "a broadcast value is copied to every subscription");

        // A value's node: the value, its position, the subscriptions
        // still to pass it (the value let go of at zero). Made, with the
        // value in it, before the position is reserved: nothing throws
        // between the reservation and the store.
        struct Node {
            SGCL_INLINE_HOT explicit Node(T&& v) noexcept(std::is_nothrow_move_constructible_v<T>)
            : value(std::in_place, std::move(v)) {
            }

            optional<T> value;
            size_t pos = 0;
            atomic<size_t> rem = {0};
        };

        struct Slot {
            atomic<tracked_ptr<Node>> node;
        };

        // The channel the readers waiting for a position wait on
        struct Round {
            SGCL_INLINE_HOT explicit Round(size_t position) noexcept
            : position(position) {
            }

            detail::ChannelState<void> ch;
            const size_t position;
        };

        // A subscription's wait, kept with the subscription for its life
        // (tokio's shape: the waker in the receiver): the position it
        // waits for, its task's frame or its thread's park word, and a
        // link in the list of them the senders walk. A wait registers
        // the position; the sender that commits past it claims the
        // registration with a compare-exchange; the subscriber is woken
        // once, a task by the sender, a thread by the sender or by a
        // thread of its chain (_wake_threads); nothing is allocated and no list shared by
        // every waiter is pushed on per value. Unsubscribed: dead, and
        // unlinked by the next walk that passes it.
        struct Sub {
            static constexpr size_t None = SIZE_MAX;

            atomic<size_t> waiting = {None};
            tracked_ptr<detail::FrameWord> frame;   // a task's, set before the registration, taken by the sender that wakes it
            atomic<uint32_t> park = {0};            // a thread's: 1 = woken
            atomic<bool> alive = {true};
            atomic<tracked_ptr<Sub>> next;
            // The threads one walk claimed, in a chain (the heads of up to
            // four parts woken by the sender, _wake_threads), and the count
            // of the chain's part this one wakes, itself first: written
            // before its wake by whoever wakes it, read after (_pass_wakes)
            atomic<tracked_ptr<Sub>> wake_next;
            atomic<size_t> wake_span = {0};
        };

        // The ring and its words, shared by the broadcast and its subscriptions
        struct State {
            SGCL_INLINE_HOT explicit State(size_t capacity)
            : ring(capacity) {
                ready.close();
            }

            SGCL_INLINE_HOT Slot& slot(size_t pos) noexcept {
                return ring[pos & (ring.size() - 1)];
            }

            SGCL_INLINE_HOT size_t reserved() const noexcept {
                return word.load(std::memory_order_seq_cst) & PositionMask;
            }

            dynamic_array<Slot> ring;
            atomic<uint64_t> word = {0};       // the positions reserved (the low bits) and the subscriptions alive (the high ones)
            atomic<size_t> committed = {0};    // the positions published, in order
            atomic<tracked_ptr<Round>> round;  // the select cases waiting for the next position, if any
            atomic<tracked_ptr<Sub>> subs;     // the subscriptions, for the wake of a receive
            detail::ChannelState<void> ready;               // closed at birth: the channel of a select case served at once
            atomic<bool> closed = {false};
        };

        static constexpr unsigned SpinBeforeWait = 1024;   // about 10 us on arm64 (isb: 9 ns), 40 on x86: the queues' window (spsc_queue.h)
        // The wait for another thread between two of its steps (a sender
        // between its reservation and its store, a commit a few
        // instructions off): the backoff's pauses for StepSpins rounds,
        // then the core given up to the system at every round, for a thread
        // the system took off its core in the middle, as the channel waits
        // for a taker (channel.h: _close_claimed_case). With pauses alone,
        // the senders a lap ahead and the readers spent whole quanta on
        // them while that thread waited for a core: 17 threads sending into
        // a ring of 16 under load made a few thousand sends a second
        // (DESIGN 1123)
        struct StepWait {
            detail::Backoff<> backoff;
            unsigned round = 0;

            void operator()() noexcept {
                if (round < StepSpins) {
                    ++round;
                    backoff();
                } else {
                    std::this_thread::yield();
                }
            }
        };

        static constexpr unsigned StepSpins = 16;
        static constexpr size_t WakeFanout = 4;   // the parked threads a walk wakes itself, each with its part of the chain (_wake_threads)
        static constexpr unsigned PositionBits = 52;
        static constexpr uint64_t PositionMask = (uint64_t(1) << PositionBits) - 1;
        static constexpr uint64_t Subscriber = uint64_t(1) << PositionBits;
        static constexpr size_t MaxSubscriptions = (size_t(1) << (64 - PositionBits)) - 1;

        // A receive copies the value out of its node and moves it on: the
        // value's own operations, the only throws of a receive (it wakes
        // nobody)
        static constexpr bool NothrowValue = std::is_nothrow_copy_constructible_v<T> && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>;

        // A capacity past the largest power of two has none to round up
        // to (std::bit_ceil's precondition): the length_error of an array
        // too large, as one below it and past the largest array is
        SGCL_INLINE_HOT static size_t _ring_size(size_t capacity) {
            if (capacity > (size_t(1) << (std::numeric_limits<size_t>::digits - 1))) [[unlikely]] {
                throw length_error("sgcl::async::broadcast");
            }
            return std::bit_ceil(capacity ? capacity : 1);
        }

    public:
        using value_type = T;
        using size_type = size_t;

        // A ring of `capacity` values, rounded up to a power of two (at least 1)
        SGCL_INLINE_HOT explicit broadcast(size_type capacity)
        : _s(make_tracked<State>(_ring_size(capacity))) {
        }

        broadcast(const broadcast&) = delete;
        broadcast& operator=(const broadcast&) = delete;

        // A subscription: a receiver with a cursor of its own into the
        // ring, starting at the next value sent
        class subscription {
        public:
            using families = sgcl::families<family::receiver>;

            subscription() noexcept = default;

            SGCL_INLINE_HOT subscription(subscription&& o) noexcept
            : _s(std::move(o._s))
            , _sub(std::move(o._sub))
            , _cursor(o._cursor)
            , _pending(o._pending)
            , _lagged(o._lagged) {
                o._s = nullptr;
                o._sub = nullptr;
            }

            subscription& operator=(subscription&& o) noexcept {
                if (this != &o) {
                    if (!detail::dies_in_sweep(_s.get())) {   // a destructor the sweep runs, on a broadcast that dies with it: nothing of it touched (README of core, rule 5)
                        _unsubscribe();
                    }
                    _s = std::move(o._s);
                    _sub = std::move(o._sub);
                    _cursor = o._cursor;
                    _pending = o._pending;
                    _lagged = o._lagged;
                    o._s = nullptr;
                    o._sub = nullptr;
                }
                return *this;
            }

            subscription(const subscription&) = delete;
            subscription& operator=(const subscription&) = delete;

            // Counts itself off the values it has not passed; run by the
            // sweep, nothing for a broadcast that dies with it (README, rule 5)
            SGCL_INLINE_HOT ~subscription() {
                if (!detail::dies_in_sweep(_s.get())) {   // if_alive() without the copy
                    _unsubscribe();
                }
            }

            // The next value, waiting for one: nothing once the broadcast
            // is closed and drained. `co_await s.receive()` in a task,
            // `s.receive().wait()` on a thread
            SGCL_INLINE_HOT auto receive() noexcept {
                return detail::make_operation([this](auto how) -> decltype(auto) {
                    if constexpr (std::is_same_v<decltype(how), detail::Awaited>) {
                        return receive_op(*this);
                    } else {
                        return _receive();
                    }
                });
            }

        private:
            optional<T> _receive() noexcept(NothrowValue) {
                if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: nothing, as from a closed and drained broadcast, at once, nothing read (README of core, rule 5)
                    return nullopt;
                }
                for (;;) {
                    if (auto v = _take()) {
                        return v;
                    }
                    if (::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_seq_cst)) {
                        return _drain();
                    }
                    for (unsigned i = 0; i < SpinBeforeWait; ++i) {   // a sender at work is nanoseconds from the next commit: looked for before the park, which costs both sides a system call
                        if (_cursor < ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_acquire) || ::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_acquire)) {
                            break;
                        }
                        detail::os::spin_pause();
                    }
                    if (_cursor < ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst)) {
                        continue;
                    }
                    _sub->park.store(0, std::memory_order_relaxed);
                    if (_register()) {
                        continue;   // a value or the close came: taken back, round again
                    }
                    sgcl::detail::parked([&] { _sub->park.wait(0, std::memory_order_acquire); });   // the sender that commits the position wakes this thread, once, or a thread it woke
                    _pass_wakes(_sub.get());
                }
            }

        public:
            // The next value if one is there, waiting for nothing
            SGCL_INLINE_HOT optional<T> try_receive() noexcept(NothrowValue) {
                if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: nothing, as from a closed and drained broadcast, nothing read (README of core, rule 5)
                    return nullopt;
                }
                return _take();
            }

            // `co_await s.receive()`: the next value, the task
            // suspended until one is sent; the wait is registered in the
            // subscription's record (Sub), as a thread's is
            class receive_op {
            public:
                bool await_ready() noexcept(NothrowValue) {
                    _value = _sub->_take();
                    if (_value) {
                        return true;
                    }
                    if (::sgcl::detail::nonnull(_sub->_s)->closed.load(std::memory_order_seq_cst)) {
                        _value = _sub->_drain();
                        _done = true;
                        return true;
                    }
                    return false;
                }

                // The frame registered with the position; a value or the
                // close that came meanwhile takes the registration back
                // and the task goes on at once, unless a sender claimed
                // it first: then its wake is on its way and the task
                // suspends for it. Nothing of the frame is touched past
                // the registration the sender may have claimed.
                template<class P>
                SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) noexcept {
                    _sub->_sub->frame = detail::frame_of(h);
                    return !_sub->_register();
                }

                SGCL_INLINE_HOT optional<T> await_resume() noexcept(NothrowValue) {
                    if (_done) {
                        return std::move(_value);
                    }
                    if (_value) {
                        return optional<T>(std::in_place, std::move(*_value));
                    }
                    return _sub->_after_wake();
                }

            private:
                friend class subscription;

                SGCL_INLINE_HOT explicit receive_op(subscription& s) noexcept
                : _sub(&s) {
                }

                subscription* _sub;
                optional<T> _value;
                bool _done = false;
            };


            // A case of a select (select.h): served when a value comes,
            // and f gets it (f(T); or f(optional<T>), which is also
            // called, with nothing, when the broadcast is closed and
            // drained). Built over the round channel's receive case, or
            // over a channel closed at birth when the value is there
            // already (the value is taken when the case is served, not
            // when it is made: another case may win)
            template<class F>
            class receive_case
            : public decltype(std::declval<detail::ChannelState<void>&>().on_receive(std::declval<F>())) {
                using Base = decltype(std::declval<detail::ChannelState<void>&>().on_receive(std::declval<F>()));

            private:
                friend class subscription;   // on_receive makes it: a constructor from internal state (RULES §4 "Types")

                // `round` kept by a copy: a tracked_ptr's move is a copy, so
                // const& and the copy into _keep are one construction where by
                // value and a move are two (RULES §4 "Parameters", DESIGN 219)
                SGCL_INLINE_HOT receive_case(subscription& s, const tracked_ptr<Round>& round, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
                : Base(_channel(s, round.get()).on_receive(std::move(f)))
                , _keep(round) {
                }

                SGCL_INLINE_HOT static detail::ChannelState<void>& _channel(subscription& s, Round* round) noexcept {   // read only, and may be null
                    return round ? round->ch : ::sgcl::detail::nonnull(s._s)->ready;
                }

                tracked_ptr<Round> _keep;   // the round lives while the case does
            };

            template<class F>
            auto on_receive(F f) {
                const bool dying = detail::dies_in_sweep(_s.get());   // a destructor the sweep runs, on a broadcast that dies with it: the case over its ready channel, which a select serves as closed (select.h: _try), with nothing; nothing of it read (README of core, rule 5)
                tracked_ptr<Round> round = dying ? nullptr : _ready_or_round();
                auto body = [this, f = std::move(f)]() mutable {
                    optional<T> v = detail::dies_in_sweep(_s.get()) ? nullopt : _after_wake();
                    if constexpr (std::is_invocable_v<F&, optional<T>>) {
                        f(std::move(v));
                    } else if (v) {
                        f(std::move(*v));
                    }
                };
                return receive_case<decltype(body)>(*this, round, std::move(body));
            }

            // The values lost before the last one received: the ring
            // lapped this subscription by that many
            SGCL_INLINE_HOT size_t lagged() const noexcept {
                return _lagged;
            }

            SGCL_INLINE_HOT bool closed() const noexcept {
                if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                    return true;
                }
                return ::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_acquire);
            }

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_s;
            }

        private:
            friend class broadcast;

            SGCL_INLINE_HOT subscription(tracked_ptr<State> s, tracked_ptr<Sub> sub, size_t cursor) noexcept
            : _s(std::move(s))
            , _sub(std::move(sub))
            , _cursor(cursor) {
            }

            // The value at the cursor, if it is committed: copied out of
            // its node and counted off; a cursor the ring has lapped moves
            // to the oldest position still in the ring and counts the
            // values it lost. The commit word is looked at before the
            // slot on purpose: a reader that looked at the slot first
            // spared itself the commit word's line on a hit, but polled
            // the slot's line while the sender was about to write it,
            // and with four readers at the senders' heels the sends
            // slowed by a fifth (measured, benchmarks.md: 1300 to 1550 ns
            // per value); the commit word is the one line the readers
            // share with the senders while they wait.
            optional<T> _take() noexcept(NothrowValue) {
                for (;;) {
                    if (_cursor >= ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst)) {
                        return nullopt;
                    }
                    tracked_ptr<Node> n = ::sgcl::detail::nonnull(_s)->slot(_cursor).node.load(std::memory_order_acquire);
                    if (n->pos == _cursor) {
                        optional<T> v(std::in_place, *n->value);
                        ++_cursor;
                        _lagged = std::exchange(_pending, 0);
                        if (n->rem.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                            n->value.reset();
                        }
                        return v;
                    }
                    size_t oldest = ::sgcl::detail::nonnull(_s)->reserved() - ::sgcl::detail::nonnull(_s)->ring.size();   // lapped: the slot holds a later lap
                    _pending += oldest - _cursor;
                    _cursor = oldest;
                }
            }

            // The wait registered: the cursor as the position waited for,
            // then the look at the commit and the close (the sender: its
            // commit, then the look at the registrations; a fence on each
            // side, one of the two sees the other). True when something is
            // there and the registration was taken back: nothing to wait
            // for. False when the wait goes on: nothing there, or a sender
            // claimed the registration between the look and the take-back,
            // whose wake is on its way.
            // Nothing of the subscription is read past the registration:
            // it lives in the task's frame, and a sender that claims the
            // registration resumes the task, which may go round, move the
            // cursor and register again on another worker while this
            // call is still on its way out (the cursor read after the
            // store once took the new registration back, and the task was
            // resumed twice: a hang in one run of three).
            bool _register() noexcept {
                Sub* sub = _sub.get();
                State* s = _s.get();
                size_t cursor = _cursor;
                sub->waiting.store(cursor, std::memory_order_seq_cst);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (cursor < s->committed.load(std::memory_order_seq_cst) || s->closed.load(std::memory_order_seq_cst)) {
                    size_t e = cursor;
                    if (sub->waiting.compare_exchange_strong(e, Sub::None, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                        sub->frame = nullptr;
                        return true;
                    }
                }
                return false;
            }

            // A thread woken with a part of a walk's chain of threads (Sub:
            // wake_next, wake_span) wakes the second half of the part, which
            // goes on the same way, then the second half of what is left,
            // to itself: the wakes of n threads, a system call each and the
            // longest step of a send that wakes threads (2 to 3.5 us a
            // thread here), are made by the threads woken, log2(n) at most
            // each, not by the sender (DESIGN 807). The links walked are of
            // threads of this part not woken yet, which nothing else reads
            // or writes (the last one's link, to the next part, is read by
            // nobody but the walk, before the wake); the part handed on is
            // its waker's no more.
            static void _pass_wakes(Sub* me) noexcept {
                size_t span = me->wake_span.load(std::memory_order_relaxed);
                while (span > 1) {
                    size_t keep = span / 2;
                    tracked_ptr<Sub> d = me->wake_next.load(std::memory_order_relaxed);
                    for (size_t i = 1; i < keep; ++i) {
                        d = d->wake_next.load(std::memory_order_relaxed);
                    }
                    d->wake_span.store(span - keep, std::memory_order_relaxed);
                    d->park.store(1, std::memory_order_release);
                    d->park.notify_one();
                    span = keep;
                }
                if (me->wake_next.load(std::memory_order_relaxed)) {   // a link into the chain dropped before the next registration: a registered thread's is null
                    me->wake_next.store(nullptr, std::memory_order_relaxed);
                }
            }

            // Whether a value is there or the broadcast is closed (a
            // select case served at once), else the round to wait on
            tracked_ptr<Round> _ready_or_round() {
                StepWait backoff;
                for (;;) {
                    auto committed = ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst);
                    if (_cursor < committed || ::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_seq_cst)) {
                        return nullptr;
                    }
                    if (_cursor > committed) {
                        backoff();
                        continue;
                    }
                    tracked_ptr<Round> round = _round_for(_cursor);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (_cursor < ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst) || ::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_seq_cst)) {
                        return nullptr;
                    }
                    return round;
                }
            }

            // The round of the position: the one there, or a new one in
            // place of none or of a stale one (a position committed
            // already, the cursor is past it, whose committer has not
            // reached it yet: closed here, for the readers on it, since
            // the committer that finds the new one leaves it alone)
            tracked_ptr<Round> _round_for(size_t position) {
                tracked_ptr<Round> round = ::sgcl::detail::nonnull(_s)->round.load(std::memory_order_seq_cst);
                tracked_ptr<Round> fresh;   // made once: a lost exchange keeps it for the next try
                for (;;) {
                    if (round && round->position >= position) {
                        return round;
                    }
                    if (!fresh) {
                        fresh = make_tracked<Round>(position);
                    }
                    if (::sgcl::detail::nonnull(_s)->round.compare_exchange_strong(round, fresh, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                        if (round) {
                            round->ch.close();
                        }
                        return fresh;
                    }
                }
            }

            // After a wake: the round closed by the commit of the
            // position the cursor was at (the value is there, or the ring
            // lapped the cursor, whose jump may land ahead of the commits:
            // a spin of a few instructions), or by the close
            optional<T> _after_wake() noexcept(NothrowValue) {
                StepWait backoff;
                for (;;) {
                    if (auto v = _take()) {
                        return v;
                    }
                    if (::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_seq_cst)) {
                        return _drain();
                    }
                    backoff();
                }
            }

            // Closed: what was reserved before is published (a sender
            // still storing finishes: a few instructions), then what is there
            optional<T> _drain() noexcept(NothrowValue) {
                StepWait backoff;
                while (::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst) != ::sgcl::detail::nonnull(_s)->reserved()) {
                    backoff();
                }
                return _take();
            }

            // Counted out, and off every value between the cursor and the
            // position reserved last (the ones that counted it in); a
            // value lapped needs nothing
            void _unsubscribe() noexcept {
                if (!_s) {
                    return;
                }
                auto w = ::sgcl::detail::nonnull(_s)->word.fetch_sub(Subscriber, std::memory_order_seq_cst);
                size_t end = w & PositionMask;
                size_t from = std::max(_cursor, end > ::sgcl::detail::nonnull(_s)->ring.size() ? end - ::sgcl::detail::nonnull(_s)->ring.size() : 0);   // the positions the ring lapped need nothing (their nodes went with their slots): the walk is the ring at most, not the lag
                for (size_t pos = from; pos < end; ++pos) {
                    auto& slot = ::sgcl::detail::nonnull(_s)->slot(pos);
                    StepWait backoff;
                    for (;;) {
                        tracked_ptr<Node> n = slot.node.load(std::memory_order_acquire);
                        if (n && n->pos >= pos) {
                            if (n->pos == pos && n->rem.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                                n->value.reset();
                            }
                            break;
                        }
                        backoff();   // the sender of the position is between its reservation and its store
                    }
                }
                _sub->alive.store(false, std::memory_order_release);   // unlinked by the next walk of the senders
                _sub = nullptr;
                _s = nullptr;
            }

            tracked_ptr<State> _s;
            tracked_ptr<Sub> _sub;
            size_t _cursor = 0;
            size_t _pending = 0;   // the values lost since the last one received
            size_t _lagged = 0;    // the values lost before the last one received
        };

        // A subscription starting at the next value sent
        subscription subscribe() {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return subscription();
            }
            detail::Backoff<> backoff;   // after a lost exchange, as at every contended word of the module
            auto w = ::sgcl::detail::nonnull(_s)->word.load(std::memory_order_seq_cst);
            for (;;) {
                if ((w >> PositionBits) >= MaxSubscriptions) {
                    throw length_error("sgcl::async::broadcast::subscribe");
                }
                if (::sgcl::detail::nonnull(_s)->word.compare_exchange_weak(w, w + Subscriber, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                    break;
                }
                backoff();
            }
            tracked_ptr<Sub> sub = make_tracked<Sub>();
            tracked_ptr<Sub> head = ::sgcl::detail::nonnull(_s)->subs.load(std::memory_order_acquire);
            for (;;) {
                sub->next.store(head, std::memory_order_relaxed);
                if (::sgcl::detail::nonnull(_s)->subs.compare_exchange_weak(head, sub, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    break;
                }
                backoff();
            }
            return subscription(_s, std::move(sub), w & PositionMask);
        }

        // The value to every subscription alive, without waiting: true;
        // false when the broadcast is closed. A value nobody subscribes
        // to is dropped.
        SGCL_INLINE_HOT bool send(const T& value) {
            return _send(T(value));
        }

        SGCL_INLINE_HOT bool send(T&& value) {
            return _send(T(std::move(value)));
        }

        // No more sends: every subscription receives what was sent, then nothing
        SGCL_INLINE_HOT void close() {
            if (detail::dies_in_sweep(_s.get())) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            if (::sgcl::detail::nonnull(_s)->closed.exchange(true, std::memory_order_seq_cst)) {
                return;
            }
            _wake(SIZE_MAX);
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return true;
            }
            return ::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_acquire);
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return ::sgcl::detail::nonnull(_s)->ring.size();
        }

        // The subscriptions alive
        SGCL_INLINE_HOT size_type subscribers() const noexcept {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return ::sgcl::detail::nonnull(_s)->word.load(std::memory_order_acquire) >> PositionBits;
        }

    private:
        bool _send(T v) {
            if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a broadcast that dies with it: false, as on a closed broadcast, nothing read (README of core, rule 5)
                return false;
            }
            if (::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_seq_cst)) {
                return false;
            }
            tracked_ptr<Node> node = make_tracked<Node>(std::move(v));
            // A position is taken only when its slot is free for this lap:
            // the position of the lap before committed (the commits are in
            // order, so the slot then holds that position's node; a slot
            // overwritten while its position was stored and not yet
            // committed stopped the commits for good, the committer finding
            // a later lap where it looked for the position). So the senders
            // run at most a ring ahead of the commit point, and a sender
            // between its reservation and its store holds up the others
            // for those few instructions alone. A sender that finds the
            // ring a lap ahead waits holding no position: one that took its
            // position first and waited after (a fetch_add) held up every
            // commit behind it while it waited, so with more senders than
            // the ring every commit waited for one given thread to get a
            // core: 48 threads into a ring of 16 under load made 2 600 sends
            // a second and a sender of a pause-only wait burned whole quanta
            // (DESIGN 1123)
            const size_t ring = ::sgcl::detail::nonnull(_s)->ring.size();
            StepWait wait;
            detail::Backoff<> backoff;   // after a lost exchange, as at every contended word of the module
            auto w = ::sgcl::detail::nonnull(_s)->word.load(std::memory_order_seq_cst);
            for (;;) {
                size_t ahead = w & PositionMask;
                if (ahead >= ring && ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst) <= ahead - ring) {
                    wait();
                    w = ::sgcl::detail::nonnull(_s)->word.load(std::memory_order_seq_cst);
                    continue;
                }
                if (::sgcl::detail::nonnull(_s)->word.compare_exchange_weak(w, w + 1, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                    break;
                }
                backoff();
            }
            size_t pos = w & PositionMask;
            size_t subscribers = w >> PositionBits;
            node->pos = pos;
            node->rem.store(subscribers, std::memory_order_relaxed);
            if (!subscribers) {
                node->value.reset();   // nobody to read it: not held
            }
            auto& slot = ::sgcl::detail::nonnull(_s)->slot(pos);
            slot.node.store(node, std::memory_order_seq_cst);
            _commit();
            return true;
        }

        // The positions committed advanced over every slot stored, by
        // whichever sender gets there; then the readers waiting for a
        // position now committed woken
        void _commit() {
            auto c = ::sgcl::detail::nonnull(_s)->committed.load(std::memory_order_seq_cst);
            auto from = c;
            for (;;) {
                tracked_ptr<Node> n = ::sgcl::detail::nonnull(_s)->slot(c).node.load(std::memory_order_seq_cst);
                if (!n || n->pos != c) {
                    break;   // not stored yet: its sender commits it, and what follows
                }
                if (::sgcl::detail::nonnull(_s)->committed.compare_exchange_weak(c, c + 1, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                    ++c;
                }
            }
            if (c != from) {
                _wake(c);
            }
        }

        // The chain of the threads one walk claimed (Sub::wake_next), n of
        // them, woken: the walk wakes the heads of up to WakeFanout parts of
        // it itself, as even as they come, and each head wakes the rest of
        // its part (subscription::_pass_wakes). A part's links are read
        // before its head is woken, the next part's head with them: after
        // the wake they are the woken thread's.
        static void _wake_threads(tracked_ptr<Sub> head, size_t n) noexcept {
            size_t parts = n < WakeFanout ? n : WakeFanout;
            for (size_t left = n; parts > 0; --parts) {
                size_t span = left / parts;
                tracked_ptr<Sub> next = head;
                for (size_t i = 0; i < span; ++i) {
                    next = next->wake_next.load(std::memory_order_relaxed);
                }
                head->wake_span.store(span, std::memory_order_relaxed);
                head->park.store(1, std::memory_order_release);   // the chain's links before the wake (the woken thread's acquire)
                head->park.notify_one();
                head = std::move(next);
                left -= span;
            }
        }

        // The subscribers waiting for a position now committed woken, and
        // the round closed if its position is below the commit (the
        // readers on it wait for a position now committed); a round for
        // a later position stays. SIZE_MAX: every round (the close).
        // The tasks among the subscribers are handed to the scheduler
        // together at the end of the walk (scheduler.h: WakeBatch), not
        // one enqueue each: an enqueue was three quarters of a step of
        // this walk, 310 ns of 420 with sixteen subscribers, most of it
        // the line of the worker's ring that every spinning worker was
        // stealing from; together, a value sent by a task to four,
        // sixteen and sixty-four subscribers that wait for it costs 2.5,
        // 7.6 and 16.8 us where it cost 3.1, 8.7 and 29.9, and one sent
        // by a thread that never waits 0.8, 4.0 and 3.3 where it cost
        // 1.2, 6.5 and 23.9, the subscribers of a quicker sender finding
        // more values there when they look and being woken less often
        // (measured, bench_async bcast and bcastth). The threads among them
        // are linked into a chain (Sub::wake_next) and woken by
        // _wake_threads, not one system call each from here: a send that
        // found 64 threads parked cost its sender 284 us of wakes and 64
        // for 16, and costs it 23 and 13, the threads woken making the
        // rest of the wakes in parallel; the last thread has the value
        // about as soon as before (298 and 89 us, now 264 and 94;
        // medians). The walk wakes up to four itself: with one head alone
        // four threads had their value 8 us later than when the sender
        // woke each (DESIGN 807; under a load of 18 to 28 on 24 cores).
        void _wake(size_t committed) {
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the commit before the look at the registrations (_register: the registration before the look at the commit)
            detail::WakeBatch batch;
            tracked_ptr<Sub> threads;   // the threads claimed, a chain (Sub::wake_next) woken by _wake_threads
            tracked_ptr<Sub> last;
            size_t claimed = 0;
            tracked_ptr<Sub> pred;
            tracked_ptr<Sub> sub = ::sgcl::detail::nonnull(_s)->subs.load(std::memory_order_acquire);
            while (sub) {
                tracked_ptr<Sub> next = sub->next.load(std::memory_order_acquire);
                if (!sub->alive.load(std::memory_order_acquire)) {   // unsubscribed: unlinked here (a lost exchange leaves it to the next walk)
                    tracked_ptr<Sub> e = sub;
                    if (pred) {
                        pred->next.compare_exchange_strong(e, next, std::memory_order_acq_rel, std::memory_order_acquire);
                    } else {
                        ::sgcl::detail::nonnull(_s)->subs.compare_exchange_strong(e, next, std::memory_order_acq_rel, std::memory_order_acquire);
                    }
                    sub = std::move(next);
                    continue;
                }
                auto w = sub->waiting.load(std::memory_order_seq_cst);
                if (w < committed && sub->waiting.compare_exchange_strong(w, Sub::None, std::memory_order_seq_cst, std::memory_order_seq_cst)) {   // claimed: this wake is the one
                    if (tracked_ptr<detail::FrameWord> frame = sub->frame) {
                        sub->frame = nullptr;   // before the frame is handed over, not after: the task resumed may register again, with its frame, while this walk is still here (a frame nulled after the enqueue once wiped that registration's, and the next claim woke nobody: a hang in one run of four)
                        batch.add(std::move(frame));
                    } else {
                        if (last) {   // sub's own link is null: a thread clears it after its wake, before it registers again (_pass_wakes)
                            // rules-lint: ok the subscriber stored is held by its waiting thread's subscription and by the list the walk found it on; the chain is read only after the release of its head's park (_wake_threads)
                            last->wake_next.store(sub, std::memory_order_relaxed);
                        } else {
                            threads = sub;
                        }
                        last = sub;
                        ++claimed;
                    }
                }
                pred = std::move(sub);
                sub = std::move(next);
            }
            try {
                batch.flush();
            } catch (...) {   // a start of the workers refused, the tasks queued: the threads claimed and the round's selects woken all the same, the first error the sender's (DESIGN 1119)
                try {
                    _wake_rest(std::move(threads), claimed, committed);
                } catch (...) {
                }
                throw;
            }
            _wake_rest(std::move(threads), claimed, committed);
        }

        // _wake's end: the threads claimed, then the round of the selects
        // waiting before the commit closed
        void _wake_rest(tracked_ptr<Sub> threads, size_t claimed, size_t committed) {
            if (threads) {
                _wake_threads(std::move(threads), claimed);
            }
            for (;;) {
                tracked_ptr<Round> round = ::sgcl::detail::nonnull(_s)->round.load(std::memory_order_seq_cst);
                if (!round || round->position >= committed) {
                    return;
                }
                if (::sgcl::detail::nonnull(_s)->round.compare_exchange_strong(round, nullptr, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                    round->ch.close();
                    return;
                }
            }
        }

        tracked_ptr<State> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::broadcast<int>) == 8);
    static_assert(alignof(sgcl::async::broadcast<int>) == 8);
}
#endif
// ABI layout end
