//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/os.h>   // SGCL_NOINLINE, SGCL_TSAN_ACQUIRE
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/family.h>
#include <sgcl/async/operation.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/concurrent/queue.h>
#include <sgcl/core/detail/park.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <thread>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // The state one select shares between its cases: each case is a
        // waiter on its channel, and every claim or cancel of any of them
        // is a compare-exchange here, so that exactly one case is served
        // (`winner`: its index) and the rest are dead entries their
        // channels drop when they reach them. The thread parks here, the
        // coroutine's frame is here (null for a thread's select), until the
        // wake hands it over. No raw handle of the coroutine: the dead
        // entries keep the state after the task's end, the frame of an
        // ended task was freed with the handle still pointing into it, and
        // an object made later at that address was held by the handle, a
        // word the collector reads as a pointer (fix-async-load-flakes)
        struct SelectState {
            // Registering: from the pushes to the look (a coroutine's and a
            // thread's select alike), published by a compare-exchange to
            // Pending; Served: claimed and served, for good (channel.h:
            // Waiter); Missed: Registering when a close, or a taker on a
            // thread that sweeps, met one of its cases: dead for every
            // taker, and the select's publication fails on it, so that the
            // select looks again (package 1518)
            enum State : int { Pending, Claimed, Cancelled, Registering, Served, Missed };

            atomic<int> state = {Pending};
            atomic<uint32_t> signal = {0};
            tracked_ptr<FrameWord> frame;
            size_t winner = 0;
        };

        template<class... Cases>
        class Select;

        // The tag of a channel's state whose lists keep their first nodes
        // in the state (ChannelState::link): made by make_linked_state,
        // which links them at once; any other state takes a node of its
        // own for each list, as before (a state that may lie off the
        // managed heap: a field of a semaphore on a stack)
        struct ChannelLinked {};

        // A delay queue's state (delay_queue.h): its receivers wait as a
        // channel's do, on a list of this channel's waiters
        template<class T>
        class DelayState;

        // The signal a semaphore's select case waits on (semaphore.h): a
        // receive case's channel of one waiter, closed once, made of this
        // channel's waiter and close
        struct SemaphoreSignal;

        // The stop of a stop source's state linked to a channel's close
        // (stop_on_close, stop_token.h; DESIGN 997): StopState::stop, which
        // starts with the dying-state test, out of line in src/async (the
        // state's type is stop_token.h's, which includes this header)
        SGCL_API void stop_linked(void* stop_state);
    }

    // A channel of Go: a queue with the synchronization of both ends. A
    // channel of capacity n buffers n elements; one of capacity 0 buffers
    // none, and a send waits until a receive takes the element, so that
    // the pair is a meeting of the two threads (a rendezvous) and not a
    // delivery to a buffer. A receive on an empty channel waits, a send
    // on a full one waits: a producer ahead of its consumer simply stops
    // (back-pressure). close() ends the stream: what was sent is still
    // received, then every receive returns nothing at once and every send
    // returns false; a range-for over the channel runs until then.
    //
    // The waiting is done either by a thread, on an atomic of its own, or
    // by a coroutine: `co_await ch.receive()` and `co_await
    // ch.send(v)` suspend the coroutine (a task<T>, or any coroutine
    // whose promise derives from managed_frame, so that the tracked
    // pointers of its frame stay roots while it waits), its frame held by
    // a waiter on the channel's list of waiters, and the send or the
    // receive that serves it hands it to the scheduler (scheduler.h),
    // which runs it on a worker; the serving thread returns at once. The
    // buffer is a ring (below), a managed array of slots made once, the
    // lists of waiters are concurrent queues, and every waiter is a managed object:
    // nothing in the channel takes a lock (a wake of a task that finds
    // the scheduler's workers stopped starts them, under the scheduler's
    // own lock: scheduler.cpp, _start), though some steps wait for
    // another thread to finish one of its own: at the ring, a slot taken
    // and not yet written or released, which a receive or a try_receive
    // on a closed channel waits out too (_receive_closed); a claim of a
    // waiter still registering, a coroutine's or a select's case, a
    // task's or a thread's (Waiter), which try_send and try_receive make
    // too when they serve a waiter (_take); a take from a list whose
    // entry a sweep of the dead holds for its look (Waiters::died); a
    // close at a select's case another taker has claimed
    // (_close_claimed_case). So try_send and try_receive never wait for
    // the other side to come, but may wait for a thread inside one of
    // those steps. Nothing frees anything, and a
    // waiter that is cancelled (its thread found the element itself) or
    // served is reclaimed by the collector. What a send does:
    // hand the element to a waiting receiver (when the buffer is empty),
    // or put it in the buffer if there is room, or wait with it until a
    // receiver moves it into the buffer; what a receive does: take from
    // the buffer, moving the first waiting sender's element in behind
    // (into an empty buffer too, and take it from there: the order of
    // the sends holds), or wait. Elements are delivered in the order they were sent by
    // each sender; between senders sending at the same moment the order
    // is theirs.
    //
    // The channel holds its queues by tracked_ptrs, so it lives where
    // one may: on a stack or inside a managed object.
    namespace detail {
    template<class T>
    class ChannelState {
        struct NoError {};

        // A waiting thread or coroutine: claimed with a compare-exchange
        // by the side that serves it (a sender gives it the element, a
        // receiver takes the element it holds), or cancelled by its own
        // side when the wait turned out unnecessary; whichever wins. A
        // thread waits on `signal`; a coroutine is made ready on the
        // scheduler through its frame, held here (`frame`) for the length
        // of the wait: the frame of a detached task has no other holder.
        // No raw handle of the coroutine, as in SelectState: a dead entry
        // outlives the frame.
        // A coroutine's waiter is pushed Registering and published Pending
        // only after the look at the channel that follows the push: a
        // waiter served before that look could have the coroutine resumed,
        // finished and the channel destroyed by its owner while the look
        // still reads it (a thread that waits blocks, and its channel
        // stays); a select's cases are pushed Registering too, a thread's
        // select included (select.h: wait). A claim that finds a waiter Registering waits for the
        // publication, a fence and a few loads away, or as long as the
        // waiter's owner is off its processor in between: 16 rounds of
        // pauses, then yields with no bound (_claim_registering), as a
        // pop waits for a slot reserved and not yet written. A select's
        // registration is longer: between its first push and its
        // publication lie the pushes of its other cases, each a node of a
        // list (managed memory), which at the memory ceiling waits for a
        // full collection; a destructor of that collection's sweep that
        // closes one of its queues, or serves it, would wait for the
        // select and the select for the sweep. So a close never waits for
        // a select registering, nor does any claim on a thread that sweeps
        // (sgcl::detail::sweeping): it marks the select's state Missed and
        // leaves the case, and the select, whose publication is a
        // compare-exchange from Registering, finds the mark and looks again
        // (select.h; package 1518). A plain waiter's registration holds no
        // allocation past its push (the node is made before it is linked),
        // so a claim waits for it on every thread. A claim is held over
        // the move of the waiter's element alone: a taker writes what the
        // waiter reads after its wake (the element, the exception its move
        // threw, kept as the caught exception's own pointer: error), then
        // marks it Served (served()), and only then does what allocates
        // or waits (the wake's push onto the scheduler's queue, a put back
        // of another waiter, the refill of the ring), so that what waits
        // for a case in a taker's hand (a close, a serve) waits for a few
        // steps that never wait for a collection. The waiter's own side
        // reads nothing of it before the wake (a thread waits on signal, a
        // coroutine is resumed), and the wake comes after Served.
        struct Waiter {
            enum State : int { Pending, Claimed, Cancelled, Registering, Served };   // Claimed is transient: the taker may put the waiter back (unclaim); Served is for good

            atomic<int> state = {Pending};
            atomic<uint32_t> signal = {0};
            tracked_ptr<detail::FrameWord> frame;   // a coroutine's (a thread's: null), until the wake hands it over
            optional<T> value;   // a waiting sender's element; the slot a waiting receiver is served in
            bool closed = false; // woken by close()
            tracked_ptr<detail::SelectState> select;   // the select this waiter is a case of, if any: the state is there
            size_t index = 0;                          // the case's index in it
            // What the move of this waiter's element threw on the other
            // side's thread (a waiting sender's element into the ring, an
            // element into a waiting receiver): woken with it, its
            // operation rethrows it, moved out (take_error). Nothing for an
            // element whose move cannot throw. The caught exception's own
            // pointer, which makes no managed memory: the taker stores it
            // under its claim, before Served (package 1518; a traced
            // StoredException is a managed object, which at the memory
            // ceiling waits for a collection)
            // plain: one exception object, from the taker's store before Served to the waiter's own read after its wake, which moves it out (take_error); a waiter never woken (its task never run again) keeps it to its sweep
            [[no_unique_address]] std::conditional_t<std::is_nothrow_move_constructible_v<T>, NoError, std::exception_ptr> error;

            SGCL_INLINE_HOT bool claim() noexcept {
                if (select) {
                    if (!_claim_case(select->state, false)) {
                        return false;
                    }
                    select->winner = index;
                    return true;
                }
                return _claim(state, Pending, Claimed, Registering);
            }

            // A close's claim: never waits for a select registering (its
            // case marked Missed: false, and dead); a plain waiter's
            // registration waited for as claim() waits for it
            SGCL_INLINE_HOT bool claim_to_close() noexcept {
                if (select) {
                    if (!_claim_case(select->state, true)) {
                        return false;
                    }
                    select->winner = index;
                    return true;
                }
                return _claim(state, Pending, Claimed, Registering);
            }

            // A coroutine's waiter after the look: on the list for good, or
            // dropped (something was there: the coroutine goes round again)
            SGCL_INLINE_HOT void publish() noexcept {
                state.store(Pending, std::memory_order_release);
            }

            SGCL_INLINE_HOT void abandon() noexcept {
                state.store(Cancelled, std::memory_order_release);
            }

            SGCL_INLINE_HOT bool cancel() noexcept {
                if (select) {
                    int e = detail::SelectState::Pending;
                    return select->state.compare_exchange_strong(e, detail::SelectState::Cancelled, std::memory_order_acq_rel, std::memory_order_acquire);
                }
                int e = Pending;
                return state.compare_exchange_strong(e, Cancelled, std::memory_order_acq_rel, std::memory_order_acquire);
            }

            SGCL_INLINE_HOT void unclaim() noexcept {   // put back to pending, by the side that claimed and could not serve
                if (select) {
                    select->state.store(detail::SelectState::Pending, std::memory_order_release);
                } else {
                    state.store(Pending, std::memory_order_release);
                }
            }

            // Served, for good, before the wake: a take that meets a waiter
            // Served or Cancelled drops it, one that meets a waiter Claimed
            // keeps it (_take), since the claimer may put it back. A taker
            // marks it so as soon as its element has moved, before what
            // allocates (Waiter above); the waiter's own thread or task
            // reads nothing of it until the wake
            SGCL_INLINE_HOT void served() noexcept {
                if (select) {
                    select->state.store(detail::SelectState::Served, std::memory_order_release);
                } else {
                    state.store(Served, std::memory_order_release);
                }
            }

            void wake() {
                served();
                notify();
            }

            // The wake of a waiter served (served()): its thread's signal,
            // or its coroutine handed to the scheduler, which may allocate
            // and may start the workers. The frame is let go of before it
            // is handed over (a tracked_ptr moved is copied): the select's
            // other cases stay on their lists until a take or a sweep drops
            // them, and each would keep the coroutine's frame through the
            // shared state
            void notify() {
                if (select) {
                    if (tracked_ptr<detail::FrameWord> f = select->frame) {
                        select->frame = nullptr;
                        detail::enqueue(std::move(f), true);
                    } else {
                        select->signal.store(1, std::memory_order_release);
                        select->signal.notify_one();
                    }
                } else if (tracked_ptr<detail::FrameWord> f = frame) {
                    frame = nullptr;
                    detail::enqueue(std::move(f), true);
                } else {
                    signal.store(1, std::memory_order_release);
                    signal.notify_one();
                }
            }

            // What the move of this waiter's element threw, moved out by the
            // waiter's own side after its wake and rethrown there: kept no
            // longer than that (fix-x X1: an exception that reaches back to
            // the waiter is a cycle while the waiter keeps it)
            [[noreturn]] void take_error() requires (!std::is_nothrow_move_constructible_v<T>) {
                std::exception_ptr e = std::move(error);
                error = nullptr;
                std::rethrow_exception(std::move(e));
            }

            SGCL_INLINE_HOT void park() noexcept {
                sgcl::detail::parked([&] { signal.wait(0, std::memory_order_acquire); });
            }

            // Claimed by a taker that has not served or put it back yet
            SGCL_INLINE_HOT bool in_hand() const noexcept {
                return (select ? select->state.load(std::memory_order_acquire) : state.load(std::memory_order_acquire)) == Claimed;
            }

            // Cancelled, served or missed, for good: an entry nobody will
            // serve, what a take drops when it reaches it and a sweep takes
            // out wherever it stands (Waiters::died). For good: a cancelled
            // or missed select registers again with a state of its own, a
            // served waiter is never put back
            SGCL_INLINE_HOT bool dead() const noexcept {
                if (select) {
                    int s = select->state.load(std::memory_order_acquire);
                    return s == detail::SelectState::Cancelled || s == detail::SelectState::Served || s == detail::SelectState::Missed;
                }
                int s = state.load(std::memory_order_acquire);
                return s == Cancelled || s == Served;
            }

        private:
            // A select's state claimed: a select registering waited for by
            // a taker on a thread of the program, marked Missed by a close
            // or on a thread that sweeps (Waiter above)
            static bool _claim_case(atomic<int>& s, bool closing) noexcept {
                int e = detail::SelectState::Pending;
                if (s.compare_exchange_strong(e, detail::SelectState::Claimed, std::memory_order_acq_rel, std::memory_order_acquire)) [[likely]] {
                    return true;
                }
                if (e != detail::SelectState::Registering) {
                    return false;
                }
                return _claim_case_registering(s, closing);
            }

            // A select met registering: marked Missed by a close or on a
            // thread that sweeps, else waited for. Out of line for the read
            // of the thread-local sweeping flag, which a caller of claim()
            // would otherwise hoist to its entry, a call through the TLV
            // descriptor on Darwin for every take (package 1518, its review's
            // D1; the shape of dies_in_sweep_slow)
            SGCL_NOINLINE static bool _claim_case_registering(atomic<int>& s, bool closing) noexcept {
                if (closing || sgcl::detail::sweeping) {
                    return _miss(s);
                }
                return _claim_registering(s, detail::SelectState::Pending, detail::SelectState::Claimed, detail::SelectState::Registering);
            }

            // Registering marked Missed, the case left (false); a select
            // published meanwhile claimed as any pending case. The mark's
            // release orders what the marker did before it (a close's
            // flag, an element published) before the select's next look,
            // which reads the mark with its failed publication
            SGCL_NOINLINE static bool _miss(atomic<int>& s) noexcept {
                int e = detail::SelectState::Registering;
                if (s.compare_exchange_strong(e, detail::SelectState::Missed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    return false;
                }
                if (e != detail::SelectState::Pending) {
                    return false;   // cancelled, or missed by another
                }
                return s.compare_exchange_strong(e, detail::SelectState::Claimed, std::memory_order_acq_rel, std::memory_order_acquire);
            }

            static bool _claim(atomic<int>& s, int pending, int claimed, int registering) noexcept {
                int e = pending;
                if (s.compare_exchange_strong(e, claimed, std::memory_order_acq_rel, std::memory_order_acquire)) [[likely]] {
                    return true;
                }
                return e == registering && _claim_registering(s, pending, claimed, registering);
            }

            // The owner is between the push and the publication (a task's
            // or a thread's select registering its cases, an allocation per
            // push): waited out with pauses, then the core given up to the
            // system after a few rounds, for an owner descheduled in the
            // middle of its registration. Off the claim's own path
            SGCL_NOINLINE static bool _claim_registering(atomic<int>& s, int pending, int claimed, int registering) noexcept {
                detail::Backoff<RingBackoffMax> backoff;
                for (unsigned round = 0;; ++round) {
                    if (round < RegisteringSpins) {
                        backoff();
                    } else {
                        std::this_thread::yield();
                    }
                    int e = pending;
                    if (s.compare_exchange_strong(e, claimed, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        return true;
                    }
                    if (e != registering) {
                        return false;
                    }
                }
            }

            static constexpr unsigned RegisteringSpins = 16;
        };

        using WaiterPtr = tracked_ptr<Waiter>;

        // A list of waiters with a count of its entries beside it, for
        // the looks a buffered channel's fast path makes: a send that
        // pushed looks for a receiver to serve, a receive that popped for
        // a sender to move in, and the lists are empty nearly always; a
        // look at the queue's head is two loads through hazard pointers
        // and their temporaries (10 ns each, measured), a look at the
        // count one. The count is added to after the push and taken from
        // after a pop, whatever the entry's state: it counts entries, not
        // pending waiters, and never more than there are, so a count seen
        // is an entry linked. The fence protocol (_fence below) holds
        // with the count as the waiter's mark: the waiter pushes, counts,
        // fences and looks at the ring; the other side changes the ring,
        // fences and looks at the count; one of the two sees the other,
        // and a waiter whose count the other side missed sees the ring
        // and goes round. Only the buffered fast paths look at the count
        // (_try_send, _refill): a rendezvous serves every element through
        // the lists, and there the round a missed count costs (a
        // cancelled entry, a waiter made again) is the common case, not
        // the rare one (measured: sixteen threads on a rendezvous 615 to
        // 1130 ns per item with the takes gated, 3700 with the count
        // added before the push so that a taker never misses it, since a
        // taker that sees a count and pops nothing serves nobody).
        // A rendezvous keeps no count: nothing of it looks at the count,
        // and the two exchanges per entry on one line cost sixteen
        // threads on a rendezvous half as much again (615 to 910 ns per
        // item, measured).
        struct Waiters {
            SGCL_INLINE_HOT explicit Waiters(bool counted) noexcept
            : counted(counted) {
            }

            SGCL_INLINE_HOT Waiters(bool counted, ChannelLinked) noexcept
            : list(concurrent::detail::QueueAccess::unlinked<WaiterPtr>())
            , counted(counted) {
            }

            SGCL_INLINE_HOT void push(const WaiterPtr& w) noexcept {
                list.push(w);
                if (counted) {
                    count.fetch_add(1, std::memory_order_seq_cst);
                }
            }

            SGCL_INLINE_HOT optional<WaiterPtr> try_pop() noexcept {
                auto w = list.try_pop();
                if (w && counted) {
                    count.fetch_sub(1, std::memory_order_relaxed);
                }
                return w;
            }

            SGCL_INLINE_HOT bool empty() const noexcept {   // the count for a counted list, the queue's head for a rendezvous (channel::empty, the looks before a park)
                return counted ? count.load(std::memory_order_acquire) <= 0 : list.empty();
            }

            // n entries of this list died where no take may come to drop
            // them: the cases of a select that another case won, or that
            // the select cancelled to look again (select.h). A take drops
            // the dead it reaches, but a list nobody takes from keeps them,
            // each with its node, its waiter and its select's state: the
            // receivers of a stop token's channel, which only the stop
            // closes, gained one per select with the token in a loop
            // (every, a write with a token, a retry's sleep), for the life
            // of the token. Counted here, and once they reach the live
            // entries the last sweep left (SweepMin at least) the list is
            // swept: every dead entry taken out wherever it stands
            // (concurrent::queue::remove_if), the live ones left in their
            // order. Amortized constant per dead entry, the list bounded by
            // its live entries now and the ones the last sweep left, and
            // the dead counted since; nothing on the paths of a send, a
            // receive or a push (the selects that lose pay, one add each).
            // The bar is raised for the length of a walk: the deaths during
            // it start no second walk of the same long list
            void died(uint32_t n = 1) noexcept {
                uint32_t d = dead.fetch_add(n, std::memory_order_relaxed) + n;
                if (d < sweep_at.load(std::memory_order_relaxed) || !dead.compare_exchange_strong(d, 0, std::memory_order_relaxed)) {
                    return;   // below the bar, or another thread's add won the sweep
                }
                sweep_at.store(UINT32_MAX, std::memory_order_relaxed);
                auto [removed, kept] = concurrent::detail::QueueAccess::remove_if(list, [](const WaiterPtr& w) noexcept { return w->dead(); });
                if (counted && removed) {
                    count.fetch_sub((long)removed, std::memory_order_relaxed);   // as a pop takes from it: after the entry is gone
                }
                sweep_at.store(kept > SweepMin ? (uint32_t)std::min<size_t>(kept, UINT32_MAX) : SweepMin, std::memory_order_relaxed);
            }

            static constexpr uint32_t SweepMin = 16;   // the dead entries the first sweep waits for

            concurrent::queue<WaiterPtr> list;
            atomic<long> count = {0};
            const bool counted;
            atomic<uint32_t> dead = {0};               // entries that died since the last sweep (died)
            atomic<uint32_t> sweep_at = {SweepMin};    // the dead that start the next sweep: the live entries the last one left
        };

        // The buffer: the bounded queue of Vyukov, a ring of slots with a
        // sequence number each, and a head and a tail that count up
        // forever. A slot whose sequence equals the tail is free for the
        // sender that wins the tail; the sender writes the element and
        // publishes the slot by setting its sequence to tail + 1, which is
        // what the receiver at that position waits to see; a receiver that
        // wins the head takes the element and sets the sequence to head +
        // the number of slots, the tail of the next lap. One compare-
        // exchange per operation, no allocation per element, and a slot
        // reserved but not yet written is nothing to a receiver (the
        // sequence says so), which is why a send that reserved a slot
        // wakes a waiting receiver after publishing it. So a receiver
        // waits for the sender of the slot at the head, and a sender for
        // the receiver of the slot at the tail a lap before: while that
        // thread is between its exchange and its store (a sender's move
        // of the element in; a receiver's move out and the element's
        // destruction in the slot; or its time off the processor), a receive at the head
        // finds nothing (try_receive answers nothing, receive waits)
        // although later sends may have put their elements in and
        // returned, and a send finds no room although later receives
        // may have returned. Senders do not hold up senders nor receivers
        // receivers. The ring has a
        // power of two of slots, at least the capacity, and the capacity
        // is enforced apart (a channel of 3 has a ring of 4); a rendezvous
        // has a ring too, of a few slots, through which a waiting sender's
        // element passes to the receiver that serves it (_refill), so that
        // the waiting senders are served in their order.
        // A ring of MinSlots (a rendezvous, a signal's channel, any capacity
        // up to 8) of small elements lies in the state itself: the same
        // slots, one object less for every such channel (a channel<void>(1)
        // was four: the state, this ring and the two lists' first nodes);
        // a larger ring, or one of large elements, is an array of its own
        struct Slot {
            atomic<size_t> seq = {0};
            optional<T> value;
        };

        static constexpr size_t MinSlots = 8;   // the ring of a rendezvous, or of a small capacity
        static constexpr bool InlineRing = sizeof(Slot) <= 64;
        struct NoSlots {};
        using InlineSlots = std::conditional_t<InlineRing, Slot[MinSlots], NoSlots>;

        // A power of two of slots, at least the capacity: a capacity past
        // the largest power of two has none (std::bit_ceil's precondition),
        // and is the length_error of an array too large; one below it and
        // past the largest array of slots is the array's own
        SGCL_INLINE_HOT static size_t _ring_size(size_t capacity) {
            if (capacity > (size_t(1) << (std::numeric_limits<size_t>::digits - 1))) [[unlikely]] {
                throw length_error("sgcl::async::channel");
            }
            return std::bit_ceil(capacity < MinSlots ? MinSlots : capacity);
        }

        // The element's own operations, the only ones that may throw on
        // the paths that wake nobody (a wake may start the scheduler)
        static constexpr bool NothrowMove = std::is_nothrow_move_constructible_v<T>;
        static constexpr bool NothrowCopy = std::is_nothrow_copy_constructible_v<T> && NothrowMove;

    public:
        using value_type = T;
        using size_type = size_t;

        // A channel of capacity n; 0, the default, is a rendezvous
        SGCL_INLINE_HOT explicit ChannelState(size_type capacity = 0)
        : _ring(InlineRing && _ring_size(capacity) == MinSlots ? 0 : _ring_size(capacity))
        , _receivers(capacity != 0)
        , _senders(capacity != 0)
        , _capacity(capacity) {
            _init_ring();
        }

        // The same with the lists' first nodes in the state: linked by
        // link() before the state is used (make_linked_state)
        SGCL_INLINE_HOT ChannelState(ChannelLinked, size_type capacity)
        : _ring(InlineRing && _ring_size(capacity) == MinSlots ? 0 : _ring_size(capacity))
        , _receivers(capacity != 0, ChannelLinked{})
        , _senders(capacity != 0, ChannelLinked{})
        , _capacity(capacity) {
            _init_ring();
        }

        // The lists linked to their first nodes: once, by the code that
        // made the state, after make_tracked let it go and before anyone
        // sees it (concurrent::queue::link)
        SGCL_INLINE_HOT void link() noexcept {
            _receivers.list.link(_first[0]);
            _senders.list.link(_first[1]);
        }

        ChannelState(const ChannelState&) = delete;
        ChannelState& operator=(const ChannelState&) = delete;

        // Sends the element: delivered, and true; or false when the
        // channel is closed, before or while the send waits. An operation:
        // `co_await ch.send(v)` in a task, `ch.send(v).wait()` on a thread
        SGCL_INLINE_HOT auto send(const T& value) noexcept(NothrowCopy) {
            return _send_operation(T(value));
        }

        SGCL_INLINE_HOT auto send(T&& value) noexcept(NothrowMove) {
            return _send_operation(T(std::move(value)));
        }

        // Sends without waiting: false when the channel is closed or full
        // (for a rendezvous: when no receiver waits). The element is moved
        // only when it is delivered (_try_send moves it into the receiver
        // or the slot it won): a send that fails leaves the argument as
        // it was. The close is not looked at apart: _try_send_tested
        // refuses a closed channel itself, in the exchange of the tail
        // that would take the slot (Closed)
        SGCL_INLINE_HOT bool try_send(const T& value) {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: false, as on a closed channel, nothing read (_try_send; README of core, rule 5)
                return false;
            }
            T v(value);
            return _try_send_tested(v);
        }

        SGCL_INLINE_HOT bool try_send(T&& value) {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: false, as on a closed channel, nothing read (_try_send; README of core, rule 5)
                return false;
            }
            return _try_send_tested(value);
        }

        // Receives the next element, waiting for one; nothing once the
        // channel is closed and drained. An operation: `co_await
        // ch.receive()` in a task, `ch.receive().wait()` on a thread
        SGCL_INLINE_HOT auto receive() noexcept {
            return detail::make_operation([this](auto how) noexcept(NothrowMove) -> decltype(auto) {   // noexcept as the element's move, both ways (receive_op, _receive)
                if constexpr (std::is_same_v<decltype(how), detail::Awaited>) {
                    return receive_op(*this);
                } else {
                    return _receive();
                }
            });
        }

    private:
        friend class ChannelState<void>;   // its signals are a channel of this kind
        friend struct SemaphoreSignal;     // its waiters and their close
        template<class> friend class DelayState;   // delay_queue.h: its receivers are waiters of this kind

        // The blocking receive, what receive().wait() does: throws only a
        // move of the element (_try_receive releases its senders quietly).
        // An element there is taken inline; the wait goes out of line, so
        // that the thread-locals it reads (the thread's record and the
        // sweeping flag, for its waiter) are not read by a receive that
        // finds an element: the compiler hoisted both reads to the entry
        // of the one function, two calls into the dynamic loader on Darwin
        // per receive and per lock of a mutex on a thread (DESIGN 688)
        SGCL_INLINE_HOT optional<T> _receive() noexcept(NothrowMove) {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: nothing read (_try_send)
                return nullopt;
            }
            if (auto v = _try_receive()) {
                return v;
            }
            return _receive_wait();
        }

        // The rest of _receive: the first look again, then the close, the
        // waiter and the park, as long as it takes
        SGCL_NOINLINE optional<T> _receive_wait() noexcept(NothrowMove) {
            for (;;) {
                if (auto v = _try_receive()) {
                    return v;
                }
                if (_is_closed()) {
                    return _receive_closed();   // what was sent before the close, to the last element
                }
                WaiterPtr me = make_tracked<Waiter>();
                _receivers.push(me);
                std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the look (_fence)
                if (_something_to_receive() && me->cancel()) {
                    continue;
                }
                me->park();
                if constexpr (!NothrowMove) {
                    if (me->error) {
                        me->take_error();   // the move of its element into this waiter threw (_serve_receivers: _fail)
                    }
                }
                if (me->value) {
                    return optional<T>(std::in_place, std::move(*me->value));
                }
            }
        }

    public:
        // Receives without waiting: nothing when the channel is empty. On
        // a closed channel it drains as receive() does (_receive_closed):
        // nothing means the end once the close was seen before the call,
        // and the only wait is for a send that took its slot before the
        // close and is moving its element in. A drain of closed() and
        // try_receive() until nothing ended at such a slot and left the
        // element there (review of fix-channel-close, F1). The look at the
        // flag on the empty path only (a held mutex's try_lock)
        SGCL_INLINE_HOT optional<T> try_receive() noexcept(NothrowMove) {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: nothing read (_try_send)
                return nullopt;
            }
            auto v = _try_receive();
            if (!v && _is_closed()) [[unlikely]] {
                return _receive_closed();
            }
            return v;
        }

        // The awaiters of receive() and send(v), for a coroutine with a
        // managed frame; the coroutine is made ready by the thread that
        // serves it and runs on a worker of the scheduler
        class receive_op {
        public:
            // noexcept as the element's move: the try, the close's drain
            // and the assignment of the optional are its only work
            SGCL_INLINE_HOT bool await_ready() noexcept(NothrowMove && std::is_nothrow_move_assignable_v<T>) {
                _value = _ch._try_receive();
                if (!_value && _ch._is_closed()) {
                    _value = _ch._receive_closed();
                    return true;
                }
                return (bool)_value;
            }

            // The waiter is Registering until the look at the channel that
            // follows the push is done (Waiter above): nobody serves it
            // before, so the coroutine, the awaiter and the channel are
            // all still here for the look. Once it is published another
            // thread may claim it and hand the coroutine to the scheduler
            // before this returns: nothing of the frame (this awaiter) is
            // touched past the publication
            template<class P>
            bool await_suspend(std::coroutine_handle<P> h) noexcept(NothrowMove && std::is_nothrow_move_assignable_v<T> && noexcept(make_tracked<Waiter>())) {
                for (;;) {
                    WaiterPtr me = make_tracked<Waiter>();
                    me->state.store(Waiter::Registering, std::memory_order_relaxed);
                    me->frame = detail::frame_of(h);
                    _me = me;   // made here the first time: on the path that suspends
                    _ch._receivers.push(me);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (!_ch._something_to_receive()) {
                        me->publish();
                        return true;   // suspended: served or woken later
                    }
                    me->abandon();
                    me->frame = nullptr;   // nobody claims it now: the dead entry keeps no frame
                    _value = _ch._try_receive();
                    if (!_value && _ch._is_closed()) {
                        _value = _ch._receive_closed();
                        _me.reset();
                        return false;
                    }
                    if (_value) {
                        _me.reset();
                        return false;
                    }
                }
            }

            // noexcept as the element's move: the rethrow below is that of
            // a move into the waiter that threw (compiled out otherwise)
            SGCL_INLINE_HOT optional<T> await_resume() noexcept(NothrowMove) {
                if (_value) {
                    return optional<T>(std::in_place, std::move(*_value));
                }
                if constexpr (!NothrowMove) {
                    if (_me && (*_me)->error) {
                        (*_me)->take_error();
                    }
                }
                if (_me && (*_me)->value) {
                    return optional<T>(std::in_place, std::move(*(*_me)->value));
                }
                return _ch._receive_closed();   // woken by the close: what was sent before it, if anything is left
            }

        private:
            template<class> friend class ChannelState;

            SGCL_INLINE_HOT explicit receive_op(ChannelState& ch) noexcept
            : _ch(ch) {
            }

            ChannelState& _ch;
            optional<T> _value;
            // The waiter, made by await_suspend: a word in the frame only
            // from there, since a WaiterPtr made with the awaiter cost the
            // paths that never wait (a receive served at once, a mutex
            // taken free) its constructor's thread-local load, a call on
            // macOS, and its destructor (engaged: never null)
            optional<WaiterPtr> _me;
        };

        class send_op {
        public:
            SGCL_INLINE_HOT bool await_ready() {
                if (_ch._try_send(_value)) {   // refuses a closed channel itself (try_send)
                    _result = true;
                    return true;
                }
                if (_ch._is_closed()) {
                    _result = false;
                    return true;
                }
                return false;
            }

            template<class P>
            bool await_suspend(std::coroutine_handle<P> h) {   // as for receive_op: Registering until the look, nothing of the frame touched past the publication
                for (;;) {
                    WaiterPtr me = make_tracked<Waiter>();
                    me->state.store(Waiter::Registering, std::memory_order_relaxed);
                    me->frame = detail::frame_of(h);
                    me->value.emplace(std::move(_value));
                    _me = me;
                    _ch._senders.push(me);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (!_ch._something_to_send_to()) {
                        me->publish();
                        return true;
                    }
                    me->abandon();
                    me->frame = nullptr;
                    _value = std::move(*_me->value);
                    _me = nullptr;
                    if (_ch._try_send(_value)) {
                        _result = true;
                        return false;
                    }
                    if (_ch._is_closed()) {
                        _result = false;
                        return false;
                    }
                }
            }

            SGCL_INLINE_HOT bool await_resume() noexcept(NothrowMove) {
                if (_me) {
                    if constexpr (!NothrowMove) {
                        if (_me->error) {
                            _me->take_error();   // the move of its element into the buffer threw (_refill)
                        }
                    }
                    return !(_me->closed && _me->value);   // the element left with a receiver or the buffer, unless the channel closed on it
                }
                return _result;
            }

        private:
            template<class> friend class ChannelState;

            SGCL_INLINE_HOT send_op(ChannelState& ch, T value) noexcept
            : _ch(ch)
            , _value(std::move(value)) {
            }

            ChannelState& _ch;
            T _value;
            WaiterPtr _me;
            bool _result = false;
        };

    private:
        SGCL_INLINE_HOT auto _send_operation(T value) noexcept(NothrowMove) {
            return detail::make_operation([this, value = std::move(value)](auto how) mutable -> decltype(auto) {
                if constexpr (std::is_same_v<decltype(how), detail::Awaited>) {
                    return send_op(*this, std::move(value));
                } else {
                    return _send(std::move(value));
                }
            });
        }

    public:
        // Closes the channel: every waiting receiver gets nothing, every
        // waiting sender false, every later send false; what was sent is
        // received first. A wake that cannot start the workers
        // (std::system_error) does not end the walk: every waiter of both lists is woken (a task
        // whose start failed runs at the workers' next start, queued by
        // the wake), and the first such error is rethrown at the end; one
        // that ended the walk left the waiters after it on their list,
        // which no close reaches again
        SGCL_INLINE_HOT void close() {
            if (detail::dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            _tail.fetch_or(Closed, std::memory_order_seq_cst);   // first the mark in the tail, which ends the pushes (Closed), then the flag: a flag seen set has the tail final
            if (_closed.exchange(true, std::memory_order_seq_cst)) {   // seq_cst: the pair with the waiters' fence-then-load of the flag (_requeue, the registrations)
                return;
            }
            std::exception_ptr failed;
            _close_list(_receivers, failed);
            _close_list(_senders, failed);
            if (void* linked = _on_close.get()) [[unlikely]] {   // a stop linked to the close (stop_on_close): stopped after both lists, once (the flag's exchange above)
                try {
                    detail::stop_linked(linked);
                } catch (...) {
                    if (!failed) {
                        failed = std::current_exception();
                    }
                }
            }
            if (failed) {
                std::rethrow_exception(failed);
            }
        }

        // The link of stop_on_close (stop_token.h, DESIGN 997): a stop
        // source's state that close() stops after it wakes both lists. Set
        // once, before the channel is published to another thread or task
        // (io::watch links the channel it makes before its task starts and
        // before it returns it): the word is written by this alone and
        // read by close() alone, so it is a plain tracked word (RULES 3.14);
        // asserted null here, which checks the once, not the publication
        SGCL_INLINE_HOT void _link_on_close(const tracked_ptr<void>& stop_state) noexcept {
            assert(!_on_close && "sgcl: a channel's close linked to a stop twice (stop_on_close): the link is set once, before the channel is published");
            _on_close = stop_state;
        }

    private:
        // Every waiter of a list woken by the close, once. A waiter in a
        // taker's hand (claimed, not yet served or put back) of this
        // channel alone is left to it, and its requeue, which looks at the
        // flag, closes it (_requeue). A case of a select in a taker's hand
        // is waited out instead (_close_claimed_case): the taker may hold
        // it through another channel of the select, whose requeue looks at
        // that channel's flag only, and the select went back to waiting
        // with this close missed (its case still on this list, which no
        // close walks again). A case of a select still registering is
        // never waited for: marked Missed (claim_to_close), it is left to
        // the select, which looks again and finds this close (Waiter)
        void _close_list(Waiters& waiters, std::exception_ptr& failed) {
            Waiter* seen = nullptr;
            while (auto w = waiters.try_pop()) {
                if ((*w)->claim_to_close()) {
                    _close_wake(*w, failed);
                } else if ((*w)->select) {
                    if (!(*w)->dead()) {   // in a taker's hand, or put back since the claim failed (not dead: a look at in_hand() could read it Pending and drop it); a select registering is Missed, dead
                        _close_claimed_case(*w, failed);
                    }
                } else if ((*w)->in_hand()) {
                    if (w->get() == seen) {
                        waiters.push(*w);
                        return;
                    }
                    if (!seen) {
                        seen = w->get();
                    }
                    waiters.push(*w);
                }
            }
        }

        // A claimed waiter woken by the close; the error of a wake that
        // cannot start the workers kept (the first), the walk goes on
        SGCL_INLINE_HOT static void _close_wake(const WaiterPtr& w, std::exception_ptr& failed) noexcept {
            w->closed = true;
            try {
                w->wake();
            } catch (...) {   // std::system_error of a start of the workers, the frame queued for the next start
                if (!failed) {
                    failed = std::current_exception();
                }
            }
        }

        // A case of a select met by a close: claimed and woken; one still
        // registering marked Missed and left to the select, which looks
        // again and finds the close (never waited for: its next push may
        // wait for a collection whose sweep runs this close, package
        // 1518); one another taker holds waited out, a few steps of the
        // taker (the move of one element in or out, then its served() or
        // its unclaim: a taker allocates and waits only after it let the
        // case go, Waiter), then closed here unless it was served (or the
        // select cancelled it); one put back meanwhile is claimed at the
        // next round. The wait depends on nothing but the taker: a move of
        // the element that itself waited for this close, or for a
        // collection (a move that makes managed memory at the memory
        // ceiling), would never end it, and no taker leaves a case claimed
        // on a throw (_refill, _try_send)
        static void _close_claimed_case(const WaiterPtr& w, std::exception_ptr& failed) noexcept {
            detail::Backoff<RingBackoffMax> backoff;
            for (unsigned round = 0;; ++round) {
                if (w->claim_to_close()) {
                    _close_wake(w, failed);
                    return;
                }
                if (w->dead()) {
                    return;   // served, cancelled, or missed (the select looks again)
                }
                if (round < ClaimedSpins) {
                    backoff();
                } else {
                    std::this_thread::yield();   // a taker descheduled with the case in its hand
                }
            }
        }

        static constexpr unsigned ClaimedSpins = 16;

    public:
        SGCL_INLINE_HOT bool closed() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return true;
            }
            return _is_closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return _capacity;
        }

        // The elements in the buffer (not the ones held by waiting senders)
        SGCL_INLINE_HOT size_type size() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            auto head = _head.load(std::memory_order_acquire);
            auto tail = _tail.load(std::memory_order_acquire) & ~Closed;
            return tail > head ? tail - head : 0;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return true;
            }
            return size() == 0 && _senders.empty();
        }

        // The entries on the two lists of waiters, live and dead, and the
        // nodes the lists hold (the tests of the sweeps: Waiters::died)
        size_type waiter_entries() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return _receivers.list.size() + _senders.list.size();
        }

        size_type waiter_nodes() const noexcept {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: the empty answer, nothing read (README of core, rule 5)
                return 0;
            }
            return concurrent::detail::QueueAccess::linked_nodes(_receivers.list) + concurrent::detail::QueueAccess::linked_nodes(_senders.list);
        }

        // A range-for over the channel: receive() until nothing comes. Lazy:
        // an element is received at the first look at it (*it, or it ==
        // end), and ++ only marks it used, so an iterator left after its ++
        // (views::take) has taken nothing more from the channel; the end is
        // std::default_sentinel, so a move-only T makes an input_range too
        class iterator {
        public:
            using iterator_concept = std::input_iterator_tag;
            using iterator_category = std::input_iterator_tag;
            using value_type = T;
            using difference_type = ptrdiff_t;
            using pointer = T*;
            using reference = T&;

            iterator() noexcept = default;

            // A look throws only T's move construction: the receive's, and
            // the element's into the iterator (_fill assigns into an empty
            // optional, which constructs and never assigns a T)
            //
            // const, as std::input_iterator asks (indirectly_readable); the
            // element is still a T&, which may be moved from
            SGCL_INLINE_HOT reference operator*() const noexcept(NothrowMove) {
                _fill();
                return *_value;
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept(NothrowMove) {
                _fill();
                return &*_value;
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                _value.reset();
                return *this;
            }

            SGCL_INLINE_HOT void operator++(int) noexcept {
                ++*this;
            }

            // At the end once the channel is closed and drained: the look
            // receives the element when it has none yet
            SGCL_INLINE_HOT friend bool operator==(const iterator& it, std::default_sentinel_t) noexcept(std::is_nothrow_move_constructible_v<T>) {   // NothrowMove spelled out: a friend of the iterator, not of the channel
                it._fill();
                return !it._ch;
            }

        private:
            template<class> friend class ChannelState;

            SGCL_INLINE_HOT explicit iterator(ChannelState* ch) noexcept
            : _ch(ch) {
            }

            SGCL_INLINE_HOT void _fill() const noexcept(NothrowMove) {
                assert(!detail::on_worker() && "a range-for over a channel blocks the worker: co_await ch.receive() in a loop from a task");
                if (!_value && _ch) {
                    _value = _ch->_receive();
                    if (!_value) {
                        _ch = nullptr;
                    }
                }
            }

            mutable ChannelState* _ch = nullptr;
            mutable optional<T> _value;
        };

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(this);
        }

        SGCL_INLINE_HOT std::default_sentinel_t end() const noexcept {
            return std::default_sentinel;
        }

        // The cases of a select (select.h): `ch.on_receive(f)` is served
        // when an element comes, and f gets it (f(T); or f(optional<T>),
        // which is also called, with nothing, when the channel is closed);
        // `ch.on_send(v, f)` when v is delivered, and f is called after
        // (a closed channel serves either case at once, without f)
        template<class F>
        class receive_case {
        public:
            using channel_type = ChannelState;
            static constexpr bool is_send = false;

            SGCL_INLINE_HOT receive_case(ChannelState& ch, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
            : _ch(&ch)
            , _f(std::move(f)) {
            }

            SGCL_INLINE_HOT ChannelState& ch() const noexcept {
                return *_ch;
            }

            // The case served: its element, or nothing (closed)
            SGCL_INLINE_HOT void run(optional<T>&& v) {
                if constexpr (std::is_invocable_v<F&, optional<T>>) {
                    _f(std::move(v));
                } else if (v) {
                    _f(std::move(*v));
                }
            }

            WaiterPtr waiter;

        private:
            ChannelState* _ch;
            F _f;
        };

        template<class F>
        class send_case {
        public:
            using channel_type = ChannelState;
            static constexpr bool is_send = true;

            SGCL_INLINE_HOT send_case(ChannelState& ch, T value, F f) noexcept(NothrowMove && std::is_nothrow_move_constructible_v<F>)
            : _ch(&ch)
            , _value(std::move(value))
            , _f(std::move(f)) {
            }

            SGCL_INLINE_HOT ChannelState& ch() const noexcept {
                return *_ch;
            }

            SGCL_INLINE_HOT T& value() noexcept {
                return _value;
            }

            SGCL_INLINE_HOT void run(bool delivered) {
                if (delivered) {
                    _f();
                }
            }

            WaiterPtr waiter;

        private:
            ChannelState* _ch;
            T _value;
            F _f;
        };

        template<class F>
        SGCL_INLINE_HOT receive_case<F> on_receive(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return receive_case<F>(*this, std::move(f));
        }

        template<class F = void (*)()>
        SGCL_INLINE_HOT send_case<F> on_send(const T& value, F f = [] {}) noexcept(NothrowCopy && std::is_nothrow_move_constructible_v<F>) {
            return send_case<F>(*this, T(value), std::move(f));
        }

        template<class F = void (*)()>
        SGCL_INLINE_HOT send_case<F> on_send(T&& value, F f = [] {}) noexcept(NothrowMove && std::is_nothrow_move_constructible_v<F>) {
            return send_case<F>(*this, T(std::move(value)), std::move(f));
        }

    private:
        template<class...> friend class detail::Select;

        // The fast path of a receive: the buffer, with the first waiting
        // sender's element moved in behind what was taken, so that the
        // order holds; when the buffer is empty, a waiting sender's element
        // is moved in the same way and taken from there, never directly
        // (a receiver that found the buffer empty may find it filled by
        // the time it reaches the senders, and an element taken directly
        // would jump the ones sent before it)
        // A sender whose element was moved in is released after this
        // receiver's last read of the channel, not before: released, it
        // may return from its send and let the channel go (a rendezvous
        // on the sender's stack), and a read after that is of nothing
        // The senders a receive releases are woken quietly (_release,
        // _refill): a wake that cannot start the workers queues the
        // sender's task for their next start and throws nothing, so that
        // the receive returns the element it popped (a throw there lost
        // it). What a receive throws is a move of its element alone.
        // Inline, the first try of _pop with nobody to refill from (a
        // receive that finds its element, a mutex taken free); the rest,
        // an empty ring, a lost exchange, a sender to move in or an
        // element whose move may throw, is _try_receive_slow, which
        // starts over (perf-async-go: the call per receive)
        SGCL_INLINE_HOT optional<T> _try_receive() noexcept(NothrowMove) {
            if constexpr (NothrowMove) {
                auto pos = _head.load(std::memory_order_relaxed);
                auto& slot = _slot(pos);
                // _pop's first round, its acquire a fence after the
                // exchange won: a relaxed load that read the sender's
                // release of the slot, then an acquire fence, order the
                // element's write before the read here as the acquire load
                // did ([atomics.fences]); the acquire load right after the
                // release of the slot by the previous operation was the
                // largest part of a mutex's lock and unlock (an
                // uncontended pair 11.1 -> 7.6 ns in a replica on arm64,
                // where a fence is dmb ishld; on x86 nothing)
                if (slot.seq.load(std::memory_order_relaxed) == pos + 1 && _head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                    std::atomic_thread_fence(std::memory_order_acquire);
                    SGCL_TSAN_ACQUIRE(&slot.seq);   // the thread sanitizer models no fence: the acquire told on the slot's word, which the sender released
                    optional<T> v(std::in_place, std::move(*slot.value));
                    slot.value.reset();
                    slot.seq.store(pos + _slot_count, std::memory_order_release);
                    if (_capacity) {   // as _try_receive_slow after its pop
                        std::atomic_thread_fence(std::memory_order_seq_cst);   // the pop before the look at the senders (_fence)
                        if (_refill_ready()) {
                            _refill_release();
                        }
                    }
                    return v;
                }
            }
            return _try_receive_slow();
        }

        // A waiting sender's element moved in behind what a receive took,
        // the sender released (_try_receive); out of line, the path where
        // a sender waits
        SGCL_NOINLINE void _refill_release() noexcept {
            if (auto w = _refill()) {
                _release(w);
            }
        }

        SGCL_NOINLINE optional<T> _try_receive_slow() noexcept(NothrowMove) {
            for (;;) {
                if (auto v = _pop()) {
                    if (_capacity) {   // a buffered channel: the first waiting sender's element moved in behind what was taken, so that the buffer stays full and the order holds. A rendezvous moves nothing in here: a waiting sender is released by the receive that takes its element (the second branch), never for an element of its own that nobody has taken
                        std::atomic_thread_fence(std::memory_order_seq_cst);   // the pop before the look at the senders (_fence)
                        if (_refill_ready()) {
                            _refill_release();
                        }
                    }
                    return v;
                }
                if (!_refill_ready()) {   // the look of _refill made here: a null WaiterPtr made and dropped on the path of an empty channel costs a thread-local load (the registration check of tracked_ptr's constructor), a call on macOS
                    return nullopt;
                }
                auto w = _refill();
                if (!w) {
                    return nullopt;
                }
                if constexpr (NothrowMove) {
                    auto v = _pop();   // the element moved in, or one another receiver left behind; either way the sender is released now
                    _release(w);
                    if (v) {
                        return v;
                    }
                } else {
                    optional<T> v;
                    try {
                        v = _pop();
                    } catch (...) {
                        _release(w);   // its element was delivered into the buffer: the move out of it is this receive's
                        throw;
                    }
                    _release(w);
                    if (v) {
                        return v;
                    }
                }
            }
        }

        // A waiter woken quietly (QuietWakes): a sender whose element a
        // receive moved in, a receiver a send served after its push into
        // the buffer; only where such a waiter is, nothing on the path of
        // an operation without one. Out of line: inlined, the
        // thread-local count of QuietWakes was loaded at the entry of
        // _try_receive, on its path that wakes nobody too (a call to the
        // thread-local's accessor on macOS, per receive)
        SGCL_NOINLINE static void _release(const WaiterPtr& w) noexcept {
            QuietWakes quiet;
            w->wake();
        }

        // The fast paths of a send: a waiting receiver served directly,
        // when the buffer holds nothing and nothing is on its way into it
        // (an element sent before is in the buffer or about to be, and
        // must come out first), or the buffer when it has room
        // A send by a destructor the sweep runs (a local of an abandoned
        // frame, a member of garbage) into a state that dies in the same
        // sweep hands nothing to a waiter: the waiters die with it, and one
        // woken would be queued while the sweep destroys and frees it. Taken
        // as delivered here, for the awaiters (a false would make a send
        // wait); try_send and the blocking send answer false before, as on
        // a closed channel (README of core, rule 5). Looked at first,
        // before anything of the state is read or written: the state's own
        // destructor may have run already in this sweep (its page first),
        // and a look at its queue of waiters read the nodes it let go of (a
        // crash at the queue's first node: frame-roots-fix), a push into its
        // ring constructed an element nothing destroys again. The test
        // loads first the count of the sweeping threads running destructors
        // (thread.h: dies_in_sweep), one relaxed load of a global while it
        // is 0, as it is at nearly every moment; the thread-local test alone
        // cost a rendezvous hop about 8 ns (pingpong 122-131 -> 132-136 ns,
        // DESIGN 597). The collector raises it for every destructor the
        // sweep runs, so it covers the locals of an abandoned frame and the
        // destructor of a managed object alike (DESIGN 599; README of core,
        // rule 5)
        bool _try_send(T& v) {
            if (detail::dies_in_sweep(this)) [[unlikely]] {
                return true;
            }
            return _try_send_tested(v);
        }

        // _try_send past its test, for the callers that made it already
        // (try_send: one load of the count a send, not two). Inline, the
        // first try of _push into a buffered channel with no receiver to
        // serve directly (a send into room, a mutex let go of); the rest
        // is _try_send_slow, which starts over (perf-async-go: the call
        // per send)
        SGCL_INLINE_HOT bool _try_send_tested(T& v) {
            if constexpr (NothrowMove) {
                if (_capacity && (_receivers.empty() || !_ring_empty())) {   // not the direct serving of _try_send_slow's first branch; the count first, one load where nobody waits
                    auto pos = _tail.load(std::memory_order_relaxed);
                    auto room = (intptr_t)(pos - _head.load(std::memory_order_relaxed));   // _push's first round (relaxed: the head is moved by relaxed exchanges, an acquire of it synchronizes with nothing; the slot is ordered by the fence below)
                    if (room >= 0 && room < (intptr_t)_capacity) {   // a closed channel's tail carries Closed, its top bit: the room negative, the slow path, which refuses it; one closed since the load fails the exchange
                        auto& slot = _slot(pos);
                        if (slot.seq.load(std::memory_order_relaxed) == pos && _tail.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                            std::atomic_thread_fence(std::memory_order_acquire);   // the last receiver's release of the slot before the write here (_try_receive: the fence for the load)
                            SGCL_TSAN_ACQUIRE(&slot.seq);
                            slot.value.emplace(std::move(v));
                            slot.seq.store(pos + 1, std::memory_order_release);
                            std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the look at the list (_fence; _try_send_slow after its push)
                            if (!_receivers.empty()) {
                                _serve_receivers();
                            }
                            return true;
                        }
                    }
                }
            }
            return _try_send_slow(v);
        }

        SGCL_NOINLINE bool _try_send_slow(T& v) {
            if (_is_closed()) {   // no element to a waiting receiver after the close (the push refuses it in its exchange: _push)
                return false;
            }
            if (_ring_empty() && (!_capacity || !_receivers.empty())) {
                if (auto w = _take(_receivers)) {
                    if constexpr (NothrowMove) {
                        w->value.emplace(std::move(v));
                    } else {
                        try {
                            w->value.emplace(std::move(v));
                        } catch (...) {
                            _requeue(_receivers, w);   // the move is this send's: the receiver waits on
                            throw;
                        }
                    }
                    w->wake();
                    return true;
                }
            }
            if (_capacity && _push(v, _capacity)) {
                std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the look at the list (_fence)
                // a receiver registered meanwhile: the ring's first element
                // is its (the order holds), taken here on its behalf; when
                // another receiver was quicker, its wait simply goes on. A
                // waiting receiver is woken with an element or with the
                // close, never to look for itself: a coroutine could not
                // wait again from where it resumes.
                // (a receiver claimed here is invisible to the other senders'
                // takes for a moment: one of them may publish, find no
                // receiver and go on; so after the receiver is put back the
                // ring is looked at again, and a receiver served if it can be)
                // (and every waiting receiver that an element is there for is
                // served, not the first alone: a slot reserved and not yet
                // written held the ones behind it back, and the sender that
                // finishes it is the one that finds them)
                // (the receivers served here are woken quietly, _release and
                // _requeue<true>, as the senders a receive releases: a wake
                // that cannot start the workers queues the receiver's task
                // for their next start and the loop goes on to the end; a
                // throw there left the receivers after it parked with their
                // elements in the ring)
                if (!_receivers.empty()) {   // the look made here: a null WaiterPtr on the path that finds nobody costs a thread-local load (_try_receive)
                    _serve_receivers();
                }
                return true;
            }
            return false;
        }

        // The receivers registered while a send pushed into the buffer,
        // served from it (_try_send_tested, where the order of the serving
        // is told); out of line, the path of a send that finds one. A
        // receiver is held over the pop of the ring's head and the moves
        // of its element alone: the waiting sender moved in behind it
        // (what _try_receive does after its pop: a take of the senders,
        // their requeues and wakes, managed memory) comes after the
        // receiver's wake, so that no claim is held over an allocation
        // (Waiter; package 1518)
        SGCL_NOINLINE void _serve_receivers() {
            auto w = _take(_receivers);
            while (w) {
                int filled;   // 1: the element in the receiver; 0: none for it; -1: woken with what the move of the element threw
                if constexpr (NothrowMove) {
                    optional<T> x = _pop();
                    if (x) {
                        w->value.emplace(std::move(*x));
                    }
                    filled = x ? 1 : 0;
                } else {
                    try {
                        filled = _fill_receiver(w) ? 1 : 0;
                    } catch (...) {
                        _fail(w, std::current_exception());   // this send is done: the move of the element taken for the receiver is the receiver's
                        filled = -1;
                    }
                }
                if (filled == 1) {
                    _release(w);   // outside the try: one wake only comes to a receiver, this or _fail's
                } else if (filled == 0) {
                    _requeue<true>(_receivers, w);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                }
                if (filled != 0) {   // a slot let go of (an element taken, or lost to its move): a waiting sender moved in behind it, as _try_receive does after its pop
                    std::atomic_thread_fence(std::memory_order_seq_cst);   // the pop before the look at the senders (_fence)
                    if (_refill_ready()) {
                        _refill_release();
                    }
                }
                w = _can_pop() && !_receivers.empty() ? _take(_receivers) : WaiterPtr();
            }
        }

        // A claimed receiver given the ring's head on its behalf, or false
        // when the ring had nothing for it after all (_serve_receivers, for
        // an element whose move may throw). Its wake, or its put back, and
        // the refill from the senders are the caller's, after the throws
        // of the moves here, the only ones
        SGCL_INLINE_HOT bool _fill_receiver(const WaiterPtr& w) {
            if (auto x = _pop()) {
                w->value.emplace(std::move(*x));
                return true;
            }
            return false;
        }

        // A claimed waiter whose element could not be moved on another
        // side's thread: woken (quietly, _release) with what the move
        // threw, which its own operation rethrows (an element whose move
        // cannot throw never comes here)
        void _fail(const WaiterPtr& w, std::exception_ptr e) noexcept {
            if constexpr (!NothrowMove) {
                w->error = std::move(e);   // before Served: what the receiver reads once it sees it (no managed memory: Waiter::error)
                _release(w);
            }
        }

        bool _send(T v) {
            if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a state that dies with it: false at once, as on a closed channel, nothing read (_try_send; README of core, rule 5)
                return false;
            }
            for (;;) {
                if (_try_send_tested(v)) {   // tested at _send's entry; refuses a closed channel itself (try_send)
                    return true;
                }
                if (_is_closed()) {
                    return false;
                }
                WaiterPtr me = make_tracked<Waiter>();
                me->value.emplace(std::move(v));
                _senders.push(me);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (_something_to_send_to() && me->cancel()) {
                    v = std::move(*me->value);
                    continue;
                }
                me->park();
                if constexpr (!NothrowMove) {
                    if (me->error) {
                        me->take_error();   // the move of its element into the buffer threw (_refill)
                    }
                }
                return !(me->closed && me->value);   // false only if the channel closed with the element still in hand
            }
        }

        // The first waiting sender's element moved into the ring (behind
        // whatever is there): the sender, for the caller to release once
        // it is done with the channel (_try_receive); null when no sender
        // waits or the ring has no room. The room is checked before the
        // sender is claimed; a sender that raced into the room since (a
        // push between the check and the claim) leaves the claimed one to
        // be put back (_requeue).
        WaiterPtr _refill() noexcept {
            auto limit = _capacity ? _capacity : _slot_count;
            if (!_can_push(limit) || (_capacity && _senders.empty())) {   // the count: a buffered channel's fast path (Waiters)
                return WaiterPtr();
            }
            // (the same for a sender claimed here and put back: a receiver
            // that popped meanwhile found no sender to refill from)
            // In a buffered channel every waiting sender the ring has room
            // for is moved in, the first given back and the others released
            // here: a slot reserved and not yet written held them back, and
            // the receiver that finishes it is the one that finds them. A
            // rendezvous moves one in per receive, so that a sender is
            // released by the receive that takes its element.
            // The walk's wakes of the other senders (and of a sender whose
            // move failed, or one put back on a closed channel) are quiet
            // (_release, _requeue<true>): a throw there left `first`
            // claimed for good and lost the receive's element. Each at its
            // rare site, nothing added where the walk wakes nobody (a
            // rendezvous: one sender pushed, handed back)
            WaiterPtr first;
            if (auto w = _take(_senders)) {
                _refill_from(first, std::move(w), limit);
            }
            return first;
        }

        // _refill's first look, for the callers that make it before the
        // call (_try_receive): false where _refill would return null at
        // once
        SGCL_INLINE_HOT bool _refill_ready() const noexcept {
            return (!_capacity || !_senders.empty()) && _can_push(_capacity ? _capacity : _slot_count);   // the count first: one load where no sender waits
        }

        // _refill's walk of the senders from the one taken, `first` the
        // one handed back; throws nothing (its wakes quiet, the moves into
        // the ring caught)
        SGCL_INLINE_HOT void _refill_from(WaiterPtr& first, WaiterPtr w, size_t limit) noexcept {
            while (w) {
                if constexpr (!NothrowMove) {
                    bool pushed;
                    try {
                        pushed = _push(*w->value, limit);
                    } catch (...) {
                        w->error = std::current_exception();   // the move of its element: its send throws it, this receive goes on (the slot was passed over: _push); before Served (_release), no managed memory (Waiter::error)
                        _release(w);
                        w = _can_push(limit) ? _take(_senders) : WaiterPtr();
                        continue;
                    }
                    if (!pushed) {
                        _requeue<true>(_senders, w);
                        std::atomic_thread_fence(std::memory_order_seq_cst);
                        w = _can_push(limit) ? _take(_senders) : WaiterPtr();
                        continue;
                    }
                    w->value.reset();
                    w->served();   // its element in the ring, its slot emptied: let go of before the walk's allocations and the receive's pop (Waiter); woken later
                    if (!first) {
                        first = w;
                    } else {
                        _release(w);
                    }
                    if (!_capacity) {
                        break;
                    }
                } else if (_push(*w->value, limit)) {
                    w->value.reset();
                    w->served();   // its element in the ring, its slot emptied: let go of before the walk's allocations and the receive's pop (Waiter); woken later
                    if (!first) {
                        first = w;
                    } else {
                        _release(w);
                    }
                    if (!_capacity) {
                        break;
                    }
                } else {
                    _requeue<true>(_senders, w);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                }
                w = _can_push(limit) ? _take(_senders) : WaiterPtr();
            }
        }

        // A claimed waiter put back at the end of its list, pending again,
        // its thread still parked or its coroutine still suspended; told
        // of a close that may have passed the list meanwhile. Quiet: the
        // close's wake throws nothing (a sender put back by a receive)
        template<bool Quiet = false>
        SGCL_INLINE_HOT void _requeue(Waiters& waiters, const WaiterPtr& w) noexcept(Quiet) {
            w->unclaim();
            waiters.push(w);
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the look at the close (close: its exchange before its walk of the list): one of the two sees the other (_fence)
            if (_is_closed(std::memory_order_seq_cst) && w->claim()) {
                w->closed = true;
                if constexpr (Quiet) {
                    _release(w);
                } else {
                    w->wake();
                }
            }
        }

        // The ring (Slot above): a push into a free slot up to `limit`
        // elements in the ring, false when full; a pop of the head's
        // element, nothing when the ring is empty or its head not yet
        // written
        bool _push(T& v, size_t limit) noexcept(NothrowMove) {
            detail::Backoff<RingBackoffMax> backoff;
            auto pos = _tail.load(std::memory_order_relaxed);
            for (;;) {
                if (pos & Closed) [[unlikely]] {   // closed: no element in after the mark (a lost exchange reloads pos with it)
                    return false;
                }
                auto room = (intptr_t)(pos - _head.load(std::memory_order_acquire));   // signed: the head loaded after the tail may have passed it (a push and a pop between the two loads), which is a stale tail, not a full ring
                if (room < 0) {
                    pos = _tail.load(std::memory_order_relaxed);
                    continue;
                }
                if (room >= (intptr_t)limit) {
                    return false;
                }
                auto& slot = _slot(pos);
                auto seq = slot.seq.load(std::memory_order_acquire);
                auto dif = (intptr_t)seq - (intptr_t)pos;
                if (dif == 0) {
                    if (_tail.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                        if constexpr (NothrowMove) {
                            slot.value.emplace(std::move(v));
                        } else {
                            try {
                                slot.value.emplace(std::move(v));
                            } catch (...) {
                                slot.seq.store(pos + 1, std::memory_order_release);   // the position won: published without an element, which the pop that reaches it passes over (concurrent::bounded_queue does the same)
                                throw;
                            }
                        }
                        slot.seq.store(pos + 1, std::memory_order_release);
                        return true;
                    }
                } else if (dif < 0) {
                    return false;
                } else {
                    pos = _tail.load(std::memory_order_relaxed);
                }
                backoff();   // a lost exchange or a stale tail: another sender is in
            }
        }

        optional<T> _pop() noexcept(NothrowMove) {
            detail::Backoff<RingBackoffMax> backoff;
            auto pos = _head.load(std::memory_order_relaxed);
            for (;;) {
                auto& slot = _slot(pos);
                auto seq = slot.seq.load(std::memory_order_acquire);
                auto dif = (intptr_t)seq - (intptr_t)(pos + 1);
                if (dif == 0) {
                    if (_head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) {
                        if constexpr (NothrowMove) {
                            optional<T> v(std::in_place, std::move(*slot.value));
                            slot.value.reset();
                            slot.seq.store(pos + _slot_count, std::memory_order_release);
                            return v;
                        } else {
                            if (!slot.value) {   // published without an element (_push): released and passed over
                                slot.seq.store(pos + _slot_count, std::memory_order_release);
                                pos = _head.load(std::memory_order_relaxed);
                                continue;
                            }
                            optional<T> v;
                            try {
                                v.emplace(std::move(*slot.value));
                            } catch (...) {
                                slot.value.reset();   // the element lost, its slot released: the ring is otherwise intact
                                slot.seq.store(pos + _slot_count, std::memory_order_release);
                                throw;
                            }
                            slot.value.reset();
                            slot.seq.store(pos + _slot_count, std::memory_order_release);
                            return v;
                        }
                    }
                } else if (dif < 0) {
                    return nullopt;
                } else {
                    pos = _head.load(std::memory_order_relaxed);
                }
                backoff();
            }
        }

        void _init_ring() noexcept {
            if constexpr (InlineRing) {
                _slots = _ring.size() ? _ring.data() : _inline;
            } else {
                _slots = _ring.data();
            }
            _slot_count = _ring.size() ? _ring.size() : size_t(MinSlots);
            for (size_t i = 0; i < _slot_count; ++i) {
                _slots[i].seq.store(i, std::memory_order_relaxed);
            }
        }

        SGCL_INLINE_HOT Slot& _slot(size_t pos) noexcept {
            return _slots[pos & (_slot_count - 1)];
        }

        SGCL_INLINE_HOT const Slot& _slot(size_t pos) const noexcept {
            return _slots[pos & (_slot_count - 1)];
        }

        // Nothing in the ring and nothing on its way into it
        SGCL_INLINE_HOT bool _ring_empty() const noexcept {
            return (_tail.load(std::memory_order_acquire) & ~Closed) == _head.load(std::memory_order_acquire);
        }

        // The close (close()) is two marks: first the top bit of the tail,
        // then the flag (_closed). A send takes its slot by an exchange of
        // the tail (_push, _try_send_tested), which fails on the mark, so
        // a send into the ring is either before the close (its slot taken,
        // its element received after the close as everything sent before
        // it) or after it, and false: with the flag alone a sender that
        // read it unset could take its slot after the close and after
        // every receiver had found the ring empty and ended, its send true
        // and its element left there (review of perf-async-go, F1). A
        // marked tail is final, and a flag seen set has it so (the mark
        // before the flag's release). Everything else looks at the flag,
        // on its own line: the receivers' looks at the close, made on the
        // tail, took its line from the senders' exchanges (threads on a
        // channel of 64, medians of 8 interleaved pairs: 120 -> 139 ns per
        // item at a load of 10; within the noise at 12). Positions count
        // up from 0 and never reach the bit (2^63 operations), the
        // sequences of the slots never carry it: a slot's sequence never
        // equals a marked tail (_can_push false), and the room of a marked
        // tail is negative (the fast path of a send not taken)
        static_assert(sizeof(size_t) == 8, "the close's mark is bit 63 of the tail");
        static constexpr size_t Closed = size_t(1) << 63;

        SGCL_INLINE_HOT bool _is_closed(std::memory_order order = std::memory_order_acquire) const noexcept {
            return _closed.load(order);
        }

        // A receive on a closed channel: what was sent before the close,
        // to the last element, then nothing. The tail is final once the
        // flag is seen, and every position below it is an element sent
        // before the close, received here or by another receiver. A slot
        // taken before the close and not yet written is no element yet for
        // _try_receive (its sender is between its exchange and its
        // publication: the move of one element) and is waited for here; a
        // receive that ended at it took the ring for empty, and the element
        // published after it had no receiver left (F1). A few pauses, then
        // the core given up to the system, for a sender descheduled
        // between the two (as _close_claimed_case waits for a taker)
        SGCL_NOINLINE optional<T> _receive_closed() noexcept(NothrowMove) {
            detail::Backoff<RingBackoffMax> backoff;
            for (unsigned round = 0;; ++round) {
                if (auto v = _try_receive()) {
                    return v;
                }
                if (_head.load(std::memory_order_acquire) == (_tail.load(std::memory_order_acquire) & ~Closed)) {
                    return nullopt;   // every element sent before the close taken
                }
                if (round < ClaimedSpins) {
                    backoff();
                } else {
                    std::this_thread::yield();
                }
            }
        }

        // The fences (marked _fence above): a waiter registers and then
        // looks at the other side, the other side changes and then looks
        // at the list; a store followed by a load may be reordered on
        // arm64, and both looks could miss, the waiter parked with its
        // element sitting there. A seq_cst fence between the store and
        // the load on each side makes one of the two see the other.
        // What a push or a pop would find now: the slot at the tail free
        // (and the ring under its limit), the slot at the head written.
        // What a waiter checks after registering, and exactly what the
        // operation checks: a slot reserved by another thread and not yet
        // finished counts as neither, so the waiter parks instead of
        // going round (allocating a waiter each time) until that thread
        // is done; the thread that finishes wakes it, a sender through
        // _take(_receivers) after publishing, a receiver through _refill
        SGCL_INLINE_HOT bool _can_push(size_t limit) const noexcept {
            auto tail = _tail.load(std::memory_order_acquire);
            return (intptr_t)(tail - _head.load(std::memory_order_acquire)) < (intptr_t)limit && _slot(tail).seq.load(std::memory_order_acquire) == tail;
        }

        SGCL_INLINE_HOT bool _can_pop() const noexcept {
            auto head = _head.load(std::memory_order_acquire);
            return _slot(head).seq.load(std::memory_order_acquire) == head + 1;
        }

        // The first pending waiter of a list, claimed; cancelled, served
        // and missed ones are dropped on the way. One claimed by another
        // taker (a case of a select claimed through another channel's
        // list, or a waiter of this one) is waited for (_take_from_hand):
        // the claimer serves it or puts it back (unclaim, _requeue), and a
        // take that put it back here and left would leave this channel's
        // element to nobody, the select parked Pending once the claimer
        // let its case go and looked at its own channel alone (package
        // 1518, the coordinator's observed (2)). The hold it waits for is
        // the claimer's move of one element and, in a delay queue, a hold
        // of that queue's lock (Waiter): no claimer waits for a take, nor
        // holds a claim while it takes, so two takes never wait for each
        // other
        static WaiterPtr _take(Waiters& waiters) noexcept {
            while (auto w = waiters.try_pop()) {
                if ((*w)->claim()) {
                    return *w;
                }
                if (!(*w)->dead() && _take_from_hand(*w)) {
                    return *w;
                }
            }
            return WaiterPtr();
        }

        // A waiter in another taker's hand waited out, as a close waits
        // for one (_close_claimed_case): claimed once it is put back
        // (Pending again; the claimer's own push of it onto its list is
        // then an entry the next take drops), or dropped once it is served
        // or cancelled. Pauses, then the core given up to the system after
        // a few rounds, for a claimer descheduled in its move. Off the
        // take's own path
        SGCL_NOINLINE static bool _take_from_hand(const WaiterPtr& w) noexcept {
            detail::Backoff<RingBackoffMax> backoff;
            for (unsigned round = 0;; ++round) {
                if (round < ClaimedSpins) {
                    backoff();
                } else {
                    std::this_thread::yield();
                }
                if (w->claim()) {
                    return true;
                }
                if (w->dead()) {
                    return false;
                }
            }
        }

        // What a registered receiver checks before parking: an element,
        // a sender or the close it might have missed. A waiting sender
        // counts only before the close's mark in the tail: after it no
        // sender's element can be moved in (_can_push), and a receiver that
        // went round for one between the mark and the flag (close())
        // allocated a waiter a round until the flag; it parks instead, and
        // the close's walk after the flag wakes it
        SGCL_INLINE_HOT bool _something_to_receive() const noexcept {
            return _can_pop() || (!_senders.empty() && !(_tail.load(std::memory_order_acquire) & Closed)) || _is_closed();
        }

        // A waiting receiver counts only with the ring empty: with an
        // element in it a sender cannot serve the receiver (the element
        // must come out first), and a stale entry of a receiver that
        // cancelled would keep a sender going round (registering,
        // cancelling, failing) while the receivers that could drain the
        // ring wait for a worker the sender holds
        SGCL_INLINE_HOT bool _something_to_send_to() const noexcept {
            return (_ring_empty() && !_receivers.empty()) || (_capacity && _can_push(_capacity)) || _is_closed();
        }

        static constexpr unsigned RingBackoffMax = 32;   // the cap of the backoff at the ring's head and tail: a long pause here leaves a slot others wait for (measured: 8, 32 and 128 alike at sixteen threads, config::backoff_max an order worse on a loaded machine)

        // The head and the tail a cache line apart (config::cache_line_size):
        // the receivers' line and the senders' line
        dynamic_array<Slot> _ring;             // a ring of its own (empty when it lies in the state)
        [[no_unique_address]] InlineSlots _inline;   // the ring of MinSlots small slots
        Slot* _slots = nullptr;                // the ring, here or there
        size_t _slot_count = 0;                // a power of two
        atomic<size_t> _head = {0};
        unsigned char _pad[config::cache_line_size - sizeof(atomic<size_t>)] = {};
        atomic<size_t> _tail = {0};            // with the close's mark (Closed)
        Waiters _receivers;
        Waiters _senders;
        atomic<bool> _closed = {false};        // set after the mark in the tail (Closed)
        const size_type _capacity;
        tracked_ptr<void> _on_close;           // a stop source's state stopped by close() (stop_on_close), or null; written once before publication
        // the lists' first nodes when the state is linked (unused
        // otherwise): last, past every word the senders and the
        // receivers contend for, so that they move none of them on its
        // cache line (written once each, by the lists' first push)
        typename concurrent::queue<WaiterPtr>::first_node _first[2];
    };

    // A channel of signals: send() carries nothing, receive() is whether
    // one came (false once closed)
    template<>
    class ChannelState<void> {
        friend struct SemaphoreSignal;   // the element of its waiters
        struct Signal {};

    public:
        using value_type = void;
        using size_type = size_t;

        SGCL_INLINE_HOT explicit ChannelState(size_type capacity = 0)
        : _ch(capacity) {
        }

        SGCL_INLINE_HOT ChannelState(ChannelLinked, size_type capacity)
        : _ch(ChannelLinked{}, capacity) {
        }

        SGCL_INLINE_HOT void link() noexcept {
            _ch.link();
        }

        // An operation: co_await or wait() gives whether the signal went
        SGCL_INLINE_HOT auto send() noexcept {
            return _ch.send(Signal{});
        }

        SGCL_INLINE_HOT bool try_send() {
            return _ch.try_send(Signal{});
        }

        // try_send past its test of a sweep's destructor, for a caller
        // that made it already (mutex::guard's unlock): the test made
        // twice, the second under [[unlikely]], had the compiler split
        // the rest of the unlock off as cold code (an out-of-line call
        // per unlock, its body outlined into fragments)
        SGCL_INLINE_HOT bool try_send_tested() {   // a closed channel refused in the exchange of the tail (try_send)
            Signal v;
            return _ch._try_send_tested(v);
        }

        // An operation: co_await or wait() gives whether a signal came;
        // noexcept both ways, since a signal's move throws nothing
        SGCL_INLINE_HOT auto receive() noexcept {
            return detail::make_operation([this](auto how) noexcept -> decltype(auto) {
                if constexpr (std::is_same_v<decltype(how), detail::Awaited>) {
                    return receive_op(_ch);
                } else {
                    return _ch._receive().has_value();
                }
            });
        }

        SGCL_INLINE_HOT bool try_receive() noexcept {
            return _ch.try_receive().has_value();
        }

        // The awaiter of receive(): whether a signal came
        class receive_op {
        public:
            SGCL_INLINE_HOT bool await_ready() noexcept {
                return _op.await_ready();
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) noexcept(noexcept(_op.await_suspend(h))) {
                return _op.await_suspend(h);
            }

            SGCL_INLINE_HOT bool await_resume() noexcept {
                return _op.await_resume().has_value();
            }

        private:
            template<class> friend class ChannelState;

            SGCL_INLINE_HOT explicit receive_op(ChannelState<Signal>& ch) noexcept
            : _op(ch) {
            }

            typename ChannelState<Signal>::receive_op _op;
        };

        // The cases of a select: f() on a signal and on the close alike
        // (both end a wait for a signal); the send case as for any channel
        template<class F>
        SGCL_INLINE_HOT auto on_receive(F f) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _ch.on_receive([f = std::move(f)](optional<Signal>) mutable { f(); });
        }

        template<class F = void (*)()>
        SGCL_INLINE_HOT auto on_send(F f = [] {}) noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _ch.on_send(Signal{}, std::move(f));
        }

        SGCL_INLINE_HOT void close() {
            _ch.close();
        }

        // The close of a wait that ended because its source is ready (the
        // reactor's readable, writable, exited), apart from one ended with
        // nothing (a cancel, the descriptor closed): the bit is written
        // here, before the close, and the close's exchange (seq_cst: a
        // release) publishes it. An event is set by its close alone
        // either way, and a wait woken by it finds it set
        SGCL_INLINE_HOT void close_ready() {
            _ready = true;
            _ch.close();
        }

        // Whether the close was close_ready(): false while the channel is
        // open. The bit is read only after the close is seen (closed():
        // an acquire load), which pairs with the release of close_ready's
        // close: the bit written before it is visible here
        SGCL_INLINE_HOT bool closed_ready() const noexcept {
            return _ch.closed() && _ready;
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _ch.closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _ch.capacity();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _ch.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _ch.empty();
        }

        size_type waiter_entries() const noexcept {
            return _ch.waiter_entries();
        }

        size_type waiter_nodes() const noexcept {
            return _ch.waiter_nodes();
        }

    private:
        ChannelState<Signal> _ch;
        bool _ready = false;   // written once before the close, read after it (close_ready, closed_ready)
    };
    }

    namespace detail {
        struct ChannelAccess;
        struct ChannelMade {};   // the tag of a handle's constructor from a state

        // A channel's state on the managed heap with its lists' first
        // nodes in it: one managed object for a ring in the state (a
        // capacity up to 8 of small elements), two for a ring of its own.
        // The lists are linked here, right after make_tracked let the state
        // go and before it is given to anyone
        template<class T>
        SGCL_INLINE_HOT tracked_ptr<ChannelState<T>> make_linked_state(size_t capacity = 0) {
            tracked_ptr<ChannelState<T>> s = make_tracked<ChannelState<T>>(ChannelLinked{}, capacity);
            s->link();
            return s;
        }

        // A channel of signals closed for good, one for the process, made
        // on the first call and never freed (a root of the library): what
        // the operations that must give a channel or a select's case answer
        // on a state that dies in the sweep in progress, in a destructor
        // the sweep runs (wait_group::on_done, stop_token::channel, the
        // case of a watch's receiver made on a dying watch; README of core,
        // rule 5), without a copy of the dying state's word. The handles
        // that may need it call it in their constructors, so that it is
        // made outside a sweep (a sweeping thread allocates nothing for it)
        SGCL_API ChannelState<void>& closed_signal() noexcept;
    }

    // The handle of a channel: one word, a tracked_ptr to the channel's
    // state (detail::ChannelState above, where the whole of it is), which
    // copies share. Passed by value into the tasks that use it
    // (`async::task<> worker(async::channel<Job> jobs)`), kept in a
    // managed object as a member, on a stack as a local; in a global or a
    // std container, as a box<async::channel<T>> (core/box.h). Made
    // by its constructor: `channel<T> ch;` a rendezvous, `channel<T> ch(n)`
    // a channel of capacity n; there is no empty channel.
    template<class T>
    class channel {
        using State = detail::ChannelState<T>;

    public:
        using families = sgcl::families<family::receiver>;

        using value_type = T;
        using size_type = size_t;
        using iterator = typename State::iterator;
        using receive_op = typename State::receive_op;
        using send_op = typename State::send_op;
        template<class F>
        using receive_case = typename State::template receive_case<F>;
        template<class F>
        using send_case = typename State::template send_case<F>;

        // A rendezvous (noexcept: a ring of a capacity of zero is never
        // too large, the one throw of the state's constructor)
        SGCL_INLINE_HOT channel() noexcept
        : _s(detail::make_linked_state<T>()) {
        }

        // A channel of capacity n; 0 is a rendezvous
        SGCL_INLINE_HOT explicit channel(size_type capacity)
        : _s(detail::make_linked_state<T>(capacity)) {
        }

        // A copy is the same channel: the copies share the state
        channel(const channel&) noexcept = default;
        channel(channel&&) noexcept = default;
        channel& operator=(const channel&) noexcept = default;
        channel& operator=(channel&&) noexcept = default;

        // The operations of the state (detail::ChannelState): an operation
        // for send and receive (`co_await ch.send(v)` in a task,
        // `ch.send(v).wait()` on a thread), the rest at once
        SGCL_INLINE_HOT auto send(const T& value) const noexcept(noexcept(std::declval<State&>().send(value))) {
            return _get()->send(value);
        }

        SGCL_INLINE_HOT auto send(T&& value) const noexcept(noexcept(std::declval<State&>().send(std::move(value)))) {
            return _get()->send(std::move(value));
        }

        SGCL_INLINE_HOT bool try_send(const T& value) const {
            return _get()->try_send(value);
        }

        SGCL_INLINE_HOT bool try_send(T&& value) const {
            return _get()->try_send(std::move(value));
        }

        SGCL_INLINE_HOT auto receive() const noexcept {
            return _get()->receive();
        }

        SGCL_INLINE_HOT optional<T> try_receive() const noexcept(std::is_nothrow_move_constructible_v<T>) {
            return _get()->try_receive();
        }

        SGCL_INLINE_HOT void close() const {
            _get()->close();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _get()->closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _get()->capacity();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _get()->size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _get()->empty();
        }

        // A range-for over the channel: receive() until nothing comes
        SGCL_INLINE_HOT iterator begin() const noexcept {
            return _get()->begin();
        }

        SGCL_INLINE_HOT std::default_sentinel_t end() const noexcept {
            return std::default_sentinel;
        }

        // The cases of a select (select.h)
        template<class F>
        SGCL_INLINE_HOT auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _get()->on_receive(std::move(f));
        }

        template<class F = void (*)()>
        SGCL_INLINE_HOT auto on_send(const T& value, F f = [] {}) const noexcept(noexcept(std::declval<State&>().on_send(value, std::move(f)))) {
            return _get()->on_send(value, std::move(f));
        }

        template<class F = void (*)()>
        SGCL_INLINE_HOT auto on_send(T&& value, F f = [] {}) const noexcept(noexcept(std::declval<State&>().on_send(std::move(value), std::move(f)))) {
            return _get()->on_send(std::move(value), std::move(f));
        }

        // The same channel: the same state
        SGCL_INLINE_HOT friend bool operator==(const channel& a, const channel& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ChannelAccess;

        SGCL_INLINE_HOT channel(detail::ChannelMade, tracked_ptr<State> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT State* _get() const noexcept {
            return _s.get();
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT channel(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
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

    // A channel of signals: send() carries nothing, receive() is whether
    // one came (false once closed); the handle as for any channel
    template<>
    class channel<void> {
        using State = detail::ChannelState<void>;

    public:
        using families = sgcl::families<family::receiver>;

        using value_type = void;
        using size_type = size_t;
        using receive_op = typename State::receive_op;

        SGCL_INLINE_HOT channel() noexcept
        : _s(detail::make_linked_state<void>()) {
        }

        SGCL_INLINE_HOT explicit channel(size_type capacity)
        : _s(detail::make_linked_state<void>(capacity)) {
        }

        channel(const channel&) noexcept = default;
        channel(channel&&) noexcept = default;
        channel& operator=(const channel&) noexcept = default;
        channel& operator=(channel&&) noexcept = default;

        SGCL_INLINE_HOT auto send() const noexcept {
            return _get()->send();
        }

        SGCL_INLINE_HOT bool try_send() const {
            return _get()->try_send();
        }

        SGCL_INLINE_HOT auto receive() const noexcept {
            return _get()->receive();
        }

        SGCL_INLINE_HOT bool try_receive() const noexcept {
            return _get()->try_receive();
        }

        template<class F>
        SGCL_INLINE_HOT auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _get()->on_receive(std::move(f));
        }

        template<class F = void (*)()>
        SGCL_INLINE_HOT auto on_send(F f = [] {}) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _get()->on_send(std::move(f));
        }

        SGCL_INLINE_HOT void close() const {
            _get()->close();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _get()->closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _get()->capacity();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _get()->size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _get()->empty();
        }

        SGCL_INLINE_HOT friend bool operator==(const channel& a, const channel& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ChannelAccess;

        SGCL_INLINE_HOT channel(detail::ChannelMade, tracked_ptr<State> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT State* _get() const noexcept {
            return _s.get();
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT channel(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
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

    template<class T>
    class receive_channel;

    namespace detail {
        // A handle over a state the library made (a timer's, the
        // reactor's, a signal's), and the state under a handle: the one
        // way between the two
        struct ChannelAccess {
            template<class T>
            SGCL_INLINE_HOT static channel<T> make(tracked_ptr<ChannelState<T>> s) noexcept {
                return channel<T>(ChannelMade{}, std::move(s));
            }

            template<class T>
            SGCL_INLINE_HOT static const tracked_ptr<ChannelState<T>>& state(const channel<T>& c) noexcept {
                return c._s;
            }

            template<class T>
            SGCL_INLINE_HOT static const tracked_ptr<ChannelState<T>>& state(const receive_channel<T>& c) noexcept {
                return c._s;
            }
        };
    }

    // A channel seen from its receiving end, Go's `<-chan T`: the same
    // channel as the handle it was made from (one word, the state's),
    // with the receive, its case and the looks, and no send and no close.
    // What the library hands out where the program only listens
    // (stop_token::channel: a close of the stop's channel would read as a
    // stop that stopped nothing), and what a function that only receives
    // takes: a channel<T> converts to it.
    template<class T>
    class receive_channel {
        using State = detail::ChannelState<T>;

    public:
        using families = sgcl::families<family::receiver>;

        using value_type = T;
        using size_type = size_t;
        using iterator = typename State::iterator;
        using receive_op = typename State::receive_op;
        template<class F>
        using receive_case = typename State::template receive_case<F>;

        // The receiving end of the channel: the same state
        SGCL_INLINE_HOT receive_channel(const channel<T>& ch) noexcept
        : _s(detail::ChannelAccess::state(ch)) {
        }

        receive_channel(const receive_channel&) noexcept = default;
        receive_channel(receive_channel&&) noexcept = default;
        receive_channel& operator=(const receive_channel&) noexcept = default;
        receive_channel& operator=(receive_channel&&) noexcept = default;

        SGCL_INLINE_HOT auto receive() const noexcept {
            return _get()->receive();
        }

        SGCL_INLINE_HOT optional<T> try_receive() const noexcept(std::is_nothrow_move_constructible_v<T>) {
            return _get()->try_receive();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _get()->closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _get()->capacity();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _get()->size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _get()->empty();
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return _get()->begin();
        }

        SGCL_INLINE_HOT std::default_sentinel_t end() const noexcept {
            return std::default_sentinel;
        }

        template<class F>
        SGCL_INLINE_HOT auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _get()->on_receive(std::move(f));
        }

        // The same channel: the same state (a channel<T> compared through
        // its receiving end)
        SGCL_INLINE_HOT friend bool operator==(const receive_channel& a, const receive_channel& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ChannelAccess;

        SGCL_INLINE_HOT State* _get() const noexcept {
            return _s.get();
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT receive_channel(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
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

    // The receiving end of a channel of signals: receive() is whether one
    // came (false once closed)
    template<>
    class receive_channel<void> {
        using State = detail::ChannelState<void>;

    public:
        using families = sgcl::families<family::receiver>;

        using value_type = void;
        using size_type = size_t;
        using receive_op = typename State::receive_op;

        SGCL_INLINE_HOT receive_channel(const channel<void>& ch) noexcept
        : _s(detail::ChannelAccess::state(ch)) {
        }

        receive_channel(const receive_channel&) noexcept = default;
        receive_channel(receive_channel&&) noexcept = default;
        receive_channel& operator=(const receive_channel&) noexcept = default;
        receive_channel& operator=(receive_channel&&) noexcept = default;

        SGCL_INLINE_HOT auto receive() const noexcept {
            return _get()->receive();
        }

        SGCL_INLINE_HOT bool try_receive() const noexcept {
            return _get()->try_receive();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _get()->closed();
        }

        SGCL_INLINE_HOT size_type capacity() const noexcept {
            return _get()->capacity();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _get()->size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _get()->empty();
        }

        template<class F>
        SGCL_INLINE_HOT auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>) {
            return _get()->on_receive(std::move(f));
        }

        SGCL_INLINE_HOT friend bool operator==(const receive_channel& a, const receive_channel& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ChannelAccess;

        SGCL_INLINE_HOT State* _get() const noexcept {
            return _s.get();
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT receive_channel(sgcl::detail::FromWord, const tracked_ptr<State>& w) noexcept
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
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::async::channel<int>) == 8);
    static_assert(alignof(sgcl::async::channel<int>) == 8);
}
#endif
// ABI layout end
