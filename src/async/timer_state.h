//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The timers' state (sgcl/async/timer.h declares it, DESIGN 574): the
// library's and the white-box tests' alone
#include <sgcl/async/scheduler.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

// The timers' thread asleep in a kqueue of its own on Apple's systems
// (SGCL_TIMERS_KQUEUE); SGCL_TIMERS_CONDVAR, a setting of the library's
// build (DESIGN 573, 574: the state is the library's alone, so no program
// depends on it and it is out of the link-time tag), puts it on a
// condition variable, as elsewhere
#if defined(__APPLE__) && !defined(SGCL_TIMERS_CONDVAR)
#define SGCL_TIMERS_KQUEUE 1
#else
#define SGCL_TIMERS_KQUEUE 0
#endif
#if SGCL_TIMERS_KQUEUE
#include <sys/event.h>
#include <unistd.h>
#endif

namespace sgcl::inline v1::async {
    namespace detail {
        // Called by the timer thread after each return from its sleep (a
        // wake by a notify, by its point or spurious), the thread's lock not
        // held, when set: a test's way to make an add while the thread is
        // awake and has not yet read _next (tests/async/timer.cpp)
        SGCL_API extern constinit std::atomic<void (*)()> timers_woken_test_hook;

        // Called by an add (Timers::add) after its push and before its look
        // at the stop's mark, no lock held, when set: a test's way to stop the
        // timers' thread between the two, so that the look finds the stop
        // ended and starts the thread itself (tests/async/timer.cpp)
        SGCL_API extern constinit std::atomic<void (*)()> timers_pushed_test_hook;

        // Called where the timers make the cells of root_ptrs for their
        // heaps, when set: a test's way to stand for a cell block made at
        // the memory ceiling, whose allocation waits for a full collection
        // (tests/async/timers_ring.cpp, DESIGN 1523)
        SGCL_API extern constinit std::atomic<void (*)()> timers_room_test_hook;

        SGCL_INLINE_HOT void timers_room_hook() {
            if (auto hook = timers_room_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
        }

        // add_weak_timer (timer.h) through Timers::add_keeping: the delay
        // queue's arm, which never throws for a refused start of the thread
        // (its timer then waits in its heap for the next start)
        SGCL_API tracked_ptr<Timer> add_weak_timer_keeping(time_point when, const weak_ptr<void>& target, void (*fire)(void*));

        // add_timer (timer.h) through Timers::add_keeping: the HTTP client's
        // idle expiry of a connection given back to its pool, which never
        // throws for a refused start of the thread (its timer then waits in
        // its heap for the next start; DESIGN 1500)
        SGCL_API tracked_ptr<Timer> add_timer_keeping(time_point when, const tracked_ptr<void>& keep, void (*fire)(void*));

        // The timers in shards, one per worker and one for every other
        // thread (a thread blocked in a call, the reactor's, the main
        // thread; a 64th worker shares it): a heap under a lock of its
        // own each, so that a worker's add takes a lock nobody else
        // takes but the timer thread's pass (a timer per wait with a
        // deadline, the HTTP server's: one mutex for all of them was 4
        // per cent of the workers' busy time at 24 workers, measured).
        // One thread still fires them all: nothing in the scheduler
        // changes (Go keeps a heap per P, fired in the P's loop, which
        // takes a park with a timeout and a look at the others' heaps
        // when stealing; the timers of waits that end in time never
        // fire, and what costs is the add and the cancel).
        //
        // A bit per shard says it may hold timers: set by an add after
        // its push, under the shard's lock; cleared by the thread only
        // under the same lock, after finding the heap empty; so an add
        // that has just pushed is never left behind a cleared bit. The
        // thread's pass looks at the shards whose bits are set. The add's
        // set and the pass's read of the bits are sequentially consistent:
        // the add sets its bit and then reads _next, the thread raises
        // _next and then reads the bits, so one of the two sees the other
        // (with a release set and an acquire read both could miss: the add
        // saw the thread's old point, earlier than its own, and lowered
        // nothing, while the pass skipped its shard, and the thread slept
        // to Never with the timer due — the fuzzer's retry_policy input,
        // a sleep of 416 ns that never woke, DESIGN 560).
        //
        // The wake: _next is the point the thread sleeps to. An add
        // lowers it with a compare-exchange when its timer is earlier,
        // and then notifies under the thread's lock. The thread, before
        // a pass, raises it to Never; after the pass, under its lock, it
        // takes the lower of what the pass found and what adds lowered it
        // to meanwhile, publishes that, and sleeps to it, the lock held
        // from the look to the wait. An add whose push came before the
        // pass looked at its shard is in the pass; one whose push came
        // after lowered _next after the thread raised it (the shard's
        // lock orders the push after the pass, and the pass after the
        // raise); one that lowers it after the look notifies under the
        // lock, which the thread holds until it waits. Sequentially
        // consistent throughout: _next is the one word both sides meet
        // at.
        //
        // The sleep itself, on macOS, is a wait in a kqueue of the
        // thread's own, on a one-shot EVFILT_TIMER armed for the point
        // with NOTE_CRITICAL, and the notify a trigger of its EVFILT_USER
        // event, which stays set until the wait takes it (so the lock
        // need not be held across the wait, nor taken by the notify).
        // The kernel lets a timer fire late by a share of its span, to
        // fire timers together (timer coalescing): a condition variable's
        // timed wait (pthread_cond_timedwait) and an EVFILT_TIMER of the
        // default urgency a quarter of it, a kevent's timeout an eighth,
        // at most a millisecond; NOTE_CRITICAL none. The timers' wakes
        // were a quarter of the sleep late: 268 us for a sleep of 1 ms,
        // 2.5 ms for one of 10 ms, where Go's (a kevent's timeout) are
        // 138 us and 1.02 ms; with NOTE_CRITICAL they are some tens of
        // microseconds, the core's way out of its idle state and the
        // worker's wake (measured 2026-10-06, bench_async sleeplat). The
        // thread wakes as often as before: once for the earliest timer.
        // An add's trigger is made only while the thread is in (or on its
        // way into) the wait, `_wake.asleep`: the thread stores it and looks
        // at _next once more, the add lowers _next and looks at it, both
        // sequentially consistent, so one sees the other. Elsewhere, and when the
        // queue cannot be made, the condition variable (Linux's timer
        // slack is 50 us).
        class Timers {
        public:
            static constexpr unsigned ShardCount = Scheduler::MaxWorkers;   // the last one every thread that is no worker shares

            SGCL_INLINE_HOT Timers() {
                scheduler_instance();   // made after the scheduler, so destroyed before it: a timer firing at exit finds the scheduler, not a destroyed one
            }

            SGCL_API ~Timers();

            SGCL_API void add(root_ptr<Timer> t);

            // add() for an owner whose arm must not fail (the delay queue's
            // timer, armed from its takes, which throw nothing; DESIGN 1090):
            // a start of the thread refused (std::system_error, the process
            // at its limit of threads) is let go of and the timer pushed all
            // the same, waiting in its heap for the next start, as a moved
            // timer and the stop's refused restart wait. Once the program is
            // ending (scheduler.h, runtime_exit) the timer is refused as add()
            // refuses it (_refused), no shard touched: never armed
            SGCL_API void add_keeping(root_ptr<Timer> t);

            // A timer of the heaps moved to an earlier point in place: its
            // owner's way to arm it earlier without a cancel and a new
            // managed Timer (the delay queue's one timer, DESIGN 1046). Under
            // its heap's lock, when it is still there, not cancelled and
            // `when` is earlier than its point: its point lowered, its place
            // moved up, and the thread told as an add tells it. False
            // otherwise (popped by a pass to fire, swept, never in a heap: a
            // simulation's world holds it), and the caller adds a new timer.
            // Once the program is ending (scheduler.h, runtime_exit): true
            // before any lock, nothing moved, the timer never fired (no
            // thread starts again) and no new one added by the caller
            SGCL_API bool move_earlier(Timer& t, time_point when);

            // The thread joined; the timers not yet due stay in the heaps and
            // fire when the next timer starts the thread again (a worker's
            // timer held during a scheduler::stop() also when the workers
            // start again: scheduler.h, timers_deferred). The join's window
            // (DESIGN 1090): the stop stores _started false before it joins,
            // so an add or a move from then on (its look before or after its
            // push) takes _start(), which finds the join in progress and
            // asks for the start at its end (_restart); the stop starts the
            // thread again then, unless the program is ending. A worker's
            // timer during a scheduler::stop() is deferred instead, as after
            // the join. A stop with nothing armed during the join starts no
            // thread. A stop while another joins the thread waits for that
            // one's end (on _settled_cv) and returns: one join of the thread
            SGCL_API void stop();

            // A timer cancelled by its owner: counted in its shard, for the sweep in add()
            SGCL_INLINE_HOT void cancelled(const Timer& t) noexcept {
                _shards[t.shard].dead.fetch_add(1, std::memory_order_relaxed);
            }

            // One cancelled without its timer at hand (a timeout case's
            // channel closed): counted in the calling thread's shard, an
            // estimate; a heap is swept anyway once it doubles (_push)
            SGCL_INLINE_HOT void cancelled() noexcept {
                _shards[std::min(Scheduler::worker_index(), ShardCount - 1)].dead.fetch_add(1, std::memory_order_relaxed);
            }

            // The timers in the heaps, for the tests
            SGCL_API size_t size();

            // Of them, the ones still armed, for the tests (the drop harness,
            // tests/drop, DESIGN 1275): neither cancelled by their owner (a
            // cancelled one leaves its heap at the heap's next sweep, not at
            // its time), nor weak on an object gone (skipped when it fires),
            // nor signalling a channel already closed (a select's timeout
            // case gone before its time closes its channel and counts the
            // timer cancelled without it at hand, timer_cancelled())
            SGCL_API size_t armed();

            // What the timers in the heaps hold beside themselves, for the
            // tests (the drop harness, DESIGN 1275): a weak pointer's cell
            // for each weak timer (one per timer, though two timers on one
            // object share a cell), and for each timer signalling a closed
            // channel that channel and the node its waiter left in its queue
            struct Held {
                size_t weak_cells = 0;
                size_t closed_channels = 0;
            };
            SGCL_API Held held();

            // The timers in each heap, for the tests: a shard sweeps its
            // cancelled once it holds sweep_at timers (64 at least, twice
            // what was live at its last sweep), so a loop of won races
            // leaves each shard it went through below max(64, twice its
            // live timers and one); the live ones may be other tests' (a
            // deadline an hour away), which is why a test compares each
            // shard with what it held before, not with a number
            SGCL_API std::vector<size_t> shard_sizes();

            // The timers each heap has room for before it grows, for the
            // tests (tests/async/timers_ring.cpp: an add that grows it)
            SGCL_API std::vector<size_t> shard_room();

            // The earliest point a timer is armed for, time_point::max() for
            // none (and for timers at max(), which never fire): what
            // manual_clock::run moves the time to. A timer cancelled and not
            // yet swept counts: its point passes with nothing fired
            SGCL_API time_point earliest();

            // Whether the thread runs (the tests of scheduler::stop())
            SGCL_API bool thread_running() noexcept;

            // The clock changed (a manual clock installed, uninstalled or
            // advanced): the thread reads the time again. After an advance
            // the call returns once every timer due at the new time has
            // fired and the thread waits for the next: what makes a test
            // deterministic
            SGCL_API void clock_changed();

            // What the thread and the adds did, for the tests: the thread's
            // looks at whether to sleep (`_wake.asleep` raised: the one an add's
            // trigger takes), its waits in the kernel and what ended each
            // (the notify's event, the armed point's timer: both may come in
            // one wait), and the adds' triggers of its wake. Monotonic from
            // the start of the process
            struct Counts {
                uint64_t sleeps;      // the thread about to wait: _wake.asleep raised (or the condition variable's look)
                uint64_t waits;       // the waits made in the kernel (a sleep may return before one: an add lowered _next)
                uint64_t by_notify;   // waits ended by a notify (an add, a stop, a change of the clock)
                uint64_t by_point;    // waits ended by the armed point
                uint64_t triggers;    // adds that told the thread (_lower), a notify each
                uint64_t added;       // timers added (add), not counting a tick put back by a pass
                uint64_t moved;       // timers moved earlier in place (move_earlier)
            };

            SGCL_API Counts counts() noexcept;

            // Every shard's heap in order (no timer earlier than its parent)
            // and every timer at its place, for the tests
            SGCL_API bool heaps_valid();

        private:
            static constexpr time_point::rep Never = std::numeric_limits<time_point::rep>::max();

            // A wake by a notify towards a point this near takes a pass rather
            // than a sleep again without one (_run, DESIGN 1046)
            static constexpr duration NearPoint = std::chrono::milliseconds(1);

            // A heap of timers whose roots are made with no shard's lock held
            // (RULES 3.8, DESIGN 1523): making a root_ptr takes a cell, and a
            // thread's cells come from a managed block of a cache line of
            // them, so a root made under the lock (a push's move, a growth
            // that moves every root, a move out into the pass's heap) could
            // wait at the memory ceiling for a collection whose sweep arms a
            // timer in the same shard. `slots` holds a root for every place,
            // null past `size`: a timer comes in by an assignment to its
            // slot's root and the heap reorders by swaps of the roots'
            // words, neither of which takes a cell; the room grows by a
            // larger set of roots made with the lock let go (_grow), the
            // timers moved into it by swaps under the lock, and is trimmed
            // where its timers fell under a quarter of it (_trim): a shard's
            // by every pass that leaves it so and by its sweep, the pass's
            // own heap at the end of every pass
            struct TimerHeap {
                std::vector<root_ptr<Timer>> slots;   // plain: a root's word a slot (its cell managed, made outside the lock); doubled when full, one growth at a time; the room past four times the kept timers (MinRoom at least) trimmed to twice them by a shard's pass and sweep, and by the pass for its own heap; DESIGN 1523
                size_t size = 0;                      // the timers in the heap: slots [0, size)
            };

            // The room of a heap that has none yet, in timers
            static constexpr size_t MinRoom = 16;

            struct alignas(config::cache_line_size) Shard {
                std::mutex m;
                TimerHeap heap;
                std::atomic<size_t> dead = {0};   // the timers cancelled since the last sweep (an estimate: a case gone after its timer fired counts too)
                size_t sweep_at = 64;             // the size at which the heap is swept whatever the count says
                uint64_t added = 0;               // counts() (under the lock)
                uint64_t moved = 0;               // counts() (under the lock)
                bool growing = false;             // under the lock: a thread makes the heap's room with the lock let go (_make_room): one at a time
                uint32_t growth_waiters = 0;      // under the lock: the pushes waiting for that growth's end
                std::atomic<uint32_t> grown{0};   // raised under the lock when that growth ends: the pushes that found the heap full wait for it
            };

            static constexpr uint32_t NoPlace = UINT32_MAX;   // Timer::place of a timer in no heap

            SGCL_INLINE_HOT static bool _later(const root_ptr<Timer>& a, const root_ptr<Timer>& b) noexcept {
                return a->when > b->when;
            }

            // A binary min-heap of the points over `h[0, n)`, the timers
            // changing places by swaps of their roots' words, which take no
            // cell. A shard's heap (`Placed`) keeps each timer's index in its
            // `place` (move_earlier finds it there); the pass's heap of the
            // due timers writes no place (a due timer's stays NoPlace, read
            // by move_earlier under the shard's lock, which the pass does not
            // hold there)
            template<bool Placed = true>
            SGCL_INLINE_HOT static void _sift_up(root_ptr<Timer>* h, size_t i) noexcept {
                while (i > 0) {
                    const size_t parent = (i - 1) / 2;
                    if (!_later(h[parent], h[i])) {
                        break;
                    }
                    h[parent].swap(h[i]);
                    if constexpr (Placed) {
                        h[i]->place = uint32_t(i);
                    }
                    i = parent;
                }
                if constexpr (Placed) {
                    h[i]->place = uint32_t(i);
                }
            }

            template<bool Placed = true>
            SGCL_INLINE_HOT static void _sift_down(root_ptr<Timer>* h, size_t n, size_t i) noexcept {
                for (;;) {
                    const size_t left = 2 * i + 1;
                    if (left >= n) {
                        break;
                    }
                    size_t least = left;
                    if (left + 1 < n && _later(h[left], h[left + 1])) {
                        least = left + 1;
                    }
                    if (!_later(h[i], h[least])) {
                        break;
                    }
                    h[i].swap(h[least]);
                    if constexpr (Placed) {
                        h[i]->place = uint32_t(i);
                    }
                    i = least;
                }
                if constexpr (Placed) {
                    h[i]->place = uint32_t(i);
                }
            }

            // The first timer out of a shard's heap into the pass's heap of
            // the due ones, which has room (_pass): the last one put in its
            // place and moved down, the first's root exchanged with the due
            // heap's free (null) slot, so the shard's slot is null again
            SGCL_INLINE_HOT static void _pop_first(TimerHeap& h, TimerHeap& due) noexcept {
                const size_t last = h.size - 1;
                h.slots[0].swap(h.slots[last]);
                h.slots[last]->place = NoPlace;
                due.slots[due.size].swap(h.slots[last]);
                h.size = last;
                if (last != 0) {
                    _sift_down(h.slots.data(), last, 0);
                }
                _sift_up<false>(due.slots.data(), due.size);
                ++due.size;
            }

            SGCL_INLINE_HOT static time_point::rep _rep(time_point t) noexcept {
                return t.time_since_epoch().count();
            }

            // Under the shard's lock (`lock`): the cancelled swept out once
            // they are half the heap, or once the heap doubled since the last
            // sweep (amortized nothing per add); then the timer in, by an
            // assignment to its slot's root (no cell: the caller's root goes
            // after the bit's read-modify-write below, which orders this
            // store before it, RULES 3.14), and the bit set. A heap with no
            // room left lets go of the lock while its room is made, or while
            // another thread makes it (_make_room), and looks again
            SGCL_INLINE_HOT void _push(Shard& sh, unsigned s, const root_ptr<Timer>& t, std::unique_lock<std::mutex>& lock) noexcept {
                for (;;) {
                    if (sh.heap.size >= sh.sweep_at || (sh.heap.size > 64 && sh.dead.load(std::memory_order_relaxed) > sh.heap.size / 2)) {
                        _sweep(sh);
                    }
                    if (sh.heap.size < sh.heap.slots.size()) [[likely]] {
                        break;
                    }
                    _make_room(sh, lock);
                }
                sh.heap.slots[sh.heap.size] = t;
                _sift_up(sh.heap.slots.data(), sh.heap.size);
                ++sh.heap.size;
                _nonempty.fetch_or(uint64_t(1) << s, std::memory_order_seq_cst);   // against the pass's read after its raise of _next: one sees the other
            }

            // A heap's room doubled (MinRoom at first), its roots made with
            // `lock` let go of (none, for the pass's own heap) and the timers
            // moved into them by swaps once it is held again; a larger room
            // made meanwhile by another thread is kept and this one let go of
            SGCL_API SGCL_NOINLINE static void _grow(TimerHeap& h, std::unique_lock<std::mutex>& lock) noexcept;

            // A shard's heap found full under `lock`: one growth at a time
            // (Shard::growing), as the delay queue's (DESIGN 1509), since a
            // room made by every push that found the heap full put as many
            // rooms as threads into the peak (DESIGN 1523: 48 threads, 167
            // to 178 rooms where 16 doublings were needed). A push that finds
            // another thread growing it waits for that growth's end parked,
            // the lock let go of, holding no lock, and the push looks again.
            // A thread that is sweeping never waits (a destructor's add: the
            // growth in flight may wait for that very collection) and makes
            // its own room. Out of line: a growth's path
            SGCL_API SGCL_NOINLINE static void _make_room(Shard& sh, std::unique_lock<std::mutex>& lock) noexcept;

            // The room past four times `keep` timers (MinRoom at least)
            // trimmed to twice them: the roots past it null, let go of from
            // the end, which frees their cells (a store of each cell's own
            // address, core's CellAllocator::free) and makes nothing, so it
            // may run under a shard's lock; the vector is not moved. The
            // room is kept within four times what the heap keeps: a heap
            // trims only once its timers fell under half what they were at
            // its last growth, and grows again only once they more than
            // doubled, so a count that stays within a factor of two of its
            // room's last growth never does both
            SGCL_INLINE_HOT static void _trim(TimerHeap& h, size_t keep) noexcept {
                const size_t floor = std::max(MinRoom, keep);
                if (h.slots.size() > 4 * floor) [[unlikely]] {
                    h.slots.erase(h.slots.begin() + std::ptrdiff_t(2 * floor), h.slots.end());
                }
            }

            // Under the shard's lock: the cancelled out of the heap (their
            // slots' roots nulled, the live ones moved down by swaps), the heap
            // made again, and its room trimmed to what is left (_trim)
            SGCL_INLINE_HOT static void _sweep(Shard& sh) noexcept {
                root_ptr<Timer>* h = sh.heap.slots.data();
                size_t kept = 0;
                for (size_t i = 0; i < sh.heap.size; ++i) {
                    if (h[i]->cancelled.load(std::memory_order_acquire) || (h[i]->ch && h[i]->ch->closed())) {
                        h[i]->place = NoPlace;
                        h[i] = nullptr;
                    } else {
                        if (kept != i) {
                            h[kept].swap(h[i]);   // into the first free slot, its root null
                        }
                        ++kept;
                    }
                }
                sh.heap.size = kept;
                for (size_t i = kept; i-- > 0;) {   // the heap made again from the last leaf up: each place set by its sift
                    _sift_down(h, kept, i);
                }
                _trim(sh.heap, kept);
                sh.dead.store(0, std::memory_order_relaxed);
                sh.sweep_at = std::max<size_t>(64, 2 * kept);
            }

            // _next lowered to the timer's point when that is earlier, and
            // the thread told
            SGCL_API void _lower(time_point when);

            // The thread started, unless the program is ending (false:
            // scheduler.h, runtime_exit), under _m: running already, nothing;
            // a worker's add during a scheduler::stop() deferred (scheduler.h:
            // timers_held); a stop joining the thread, the start asked of
            // the stop's end (_restart); else _launch(). True but when the
            // program is ending. `armed`: an add's timer already in its heap
            // (the look after the push, DESIGN 1090), cancelled
            // when the launch throws, so that the error means nothing armed
            // (_launch_for)
            SGCL_API bool _start(Timer* armed = nullptr);

            // _start() for an arm that must not fail (a move earlier,
            // add_keeping): false when the program is ending or the start is
            // refused (std::system_error let go of); the callers tell the two
            // apart by runtime_exiting() where it matters (add_keeping, before
            // its push), a refused start leaving the timer in its heap for
            // the next start
            SGCL_API bool _start_keeping() noexcept;

            // _launch() for an add's timer already in its heap (the look
            // after the push), under _m: refused
            // (std::system_error), the timer cancelled and the error
            // rethrown while it is still in its heap; out of it (a thread
            // started and stopped since fired it, or a sweep took it
            // cancelled), the error let go of: true
            SGCL_API bool _launch_for(Timer& t);

            // Under _m: the thread made, _running and _started set
            // (std::system_error from std::thread: nothing set)
            SGCL_API void _launch();

            // A timer added once the program is ending, with no thread to
            // fire it: never armed. A task waiting on it stays parked, as a
            // task parked at exit does; a thread's wait on a channel (a
            // sleep, an after, a timeout) ends at once, the channel closed,
            // rather than never
            SGCL_API static void _refused(const Timer& t);

            SGCL_API void _run();

            // Every timer due at `now` fired, in their order (the due ones
            // gathered from the shards into a heap of the pass's own, a
            // tick due again before `now` back into it), the shards found
            // empty cleared from the mask; the earliest point left
            SGCL_API SGCL_NOINLINE time_point _pass(time_point now);

            // The thread asleep until told, and to `target`, the point it
            // published, when `timed`; the lock held on the way in and
            // out; a wake may be spurious (the loop looks again)
            SGCL_API void _sleep(std::unique_lock<std::mutex>& lock, time_point::rep target, bool timed);

            // The thread told: a timer earlier than its point, a stop, a
            // change of the clock
            SGCL_API void _notify() noexcept;

#if SGCL_TIMERS_KQUEUE
            static constexpr uintptr_t TimerIdent = 1;   // the one-shot timer of the sleep
            static constexpr uintptr_t WakeIdent = 2;    // the user event of a notify

            SGCL_INLINE_HOT void _trigger() noexcept {
                struct kevent ev;
                EV_SET(&ev, WakeIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
                (void)::kevent(_kq, &ev, 1, nullptr, 0, nullptr);
            }

            // Under _m, before the first thread: the queue and its user
            // event; left at -1 when either fails
            SGCL_API void _open_queue() noexcept;
#endif

            SGCL_API static void _fire(const root_ptr<Timer>& t);

            Shard _shards[ShardCount];
            std::atomic<uint64_t> _nonempty = {0};         // a bit per shard that may hold timers
            std::atomic<time_point::rep> _next = {Never};  // the point the thread sleeps to
            std::atomic<bool> _started = {false};          // the thread started and no stop's mark since (an add's look without the lock, before and after its push: stop)
            TimerHeap _due;                                // the pass's heap of the due timers (the thread's alone; its room made with no shard's lock held, trimmed at the end of every pass: _pass)
            size_t _due_recent = 0;                        // the most timers due in one of the passes before, an eighth of it let go of at every pass (the thread's alone): what the pass's heap keeps room for
            std::mutex _m;
            std::condition_variable _cv;                   // the thread's sleep without the kqueue
            std::condition_variable _settled_cv;
#if SGCL_TIMERS_KQUEUE
            int _kq = -1;                                  // the thread's queue (_sleep): set under _m before the first thread, read by the adds after _started
#endif
            // The thread's sleep as the adds see it, on a line of its own
            // (RULES 6): `asleep`, the thread in (or on its way into) its
            // wait in the queue, an add's trigger needed, written by the
            // thread and taken down by the add that triggers (_lower); and
            // the count of the triggers (counts()), which that add writes on
            // the line it has just taken (on a line of its own, the count
            // cost the add a line's move per trigger: a sleep of a
            // microsecond after another 4 to 9 per cent slower, measured)
            struct alignas(config::cache_line_size) Wake {
                std::atomic<bool> asleep = {false};
                std::atomic<uint64_t> triggers = {0};
            };
            Wake _wake;
            // The thread's counts of counts(), on a line of their own (one
            // writer)
            struct alignas(config::cache_line_size) ThreadCounts {
                std::atomic<uint64_t> sleeps = {0};
                std::atomic<uint64_t> waits = {0};
                std::atomic<uint64_t> by_notify = {0};
                std::atomic<uint64_t> by_point = {0};
            };
            ThreadCounts _thread_counts;
            std::thread _thread;
            bool _stop = false;
            bool _running = false;   // the thread started and not yet joined (under _m: the thread object itself is not looked at by two threads); with _stop, a stop joining it
            bool _restart = false;   // a timer armed during a stop's join: the stop starts the thread again at its end (under _m)
            uint64_t _epoch = 0;     // bumped by every change of the clock
            uint64_t _settled = 0;   // the epoch the thread last found nothing due at
        };
    }
}
