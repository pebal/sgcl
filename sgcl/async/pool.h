//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/async/scheduler.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/operation.h>
#include <sgcl/async/select.h>
#include <sgcl/async/semaphore.h>
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/async/timer.h>

#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A pool of resources made by a function of the program (deadpool and
    // bb8 in Rust, HikariCP, the pool of Go's database/sql): connections to a
    // database, an LDAP or AMQP server, SSH sessions. get() hands out an idle
    // resource or makes a new one while fewer than max_size are out, and
    // waits otherwise; the lease it gives returns the resource to the pool
    // when it is destroyed. A resource older than max_lifetime, or idle
    // longer than max_idle_time, is dropped when the pool next looks at it;
    // one that fails the health check is dropped when it would be handed
    // out; one returned past max_idle is dropped.
    //
    // How it is made: the leases out and the resources being made are
    // permits counted against max_size; the permits, the idle resources (a
    // vector, the newest handed out first, a warm connection, the oldest
    // dropped first) and the list of the gets waiting lie under one small
    // lock, as database/sql keeps them under one mutex. A get of an idle
    // resource is one hold of the lock; a lease's end hands its resource,
    // its permit with it, to the first get waiting (no permit given back and
    // taken again). With a semaphore for the permits and a lock for the idle
    // ones a get and its end took six atomic operations (34 ns against Go's
    // 18) and 16 tasks on 4 resources contended on two locks (1450-1850 ns
    // against Go's 630-1070); one lock: 24 ns and 240-400 ns.

    // How a get gave up
    class SGCL_TYPE_VISIBLE pool_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        enum class reason : uint8_t {
            closed,      // the pool is closed
            timed_out,   // no resource came in the time given
            failed       // the function that makes a resource failed
        };

        SGCL_INLINE_HOT explicit pool_error(reason r, string detail = string()) noexcept
        : _reason(r)
        , _detail(std::move(detail)) {
        }

        SGCL_INLINE_HOT reason why() const noexcept {
            return _reason;
        }

        // What happened; for a failure, the maker's error after a colon
        SGCL_API string message() const;

        friend bool operator==(const pool_error& a, const pool_error& b) noexcept {
            return a._reason == b._reason && a._detail == b._detail;
        }

    private:
        reason _reason;
        string _detail;
    };

    // The pool's limits; a duration of zero is no limit
    struct pool_options {
        size_t max_size = 16;                         // resources out (and being made) at once, at least 1
        size_t max_idle = 16;                         // idle resources kept
        duration max_lifetime = duration::zero();     // a resource older is dropped
        duration max_idle_time = duration::zero();    // an idle resource unused longer is dropped
    };

    template<class T>
    class pool;

    namespace detail {
        // Called, when set, where a pool is about to allocate room for
        // one of its lists (a growth of the idle list, room for the
        // expired), which it does before it takes its lock (RULES 3.8):
        // a test's way to force a full collection at that point, whose
        // sweep ends a lease of the same pool (DESIGN 686)
        SGCL_API extern constinit std::atomic<void (*)()> pool_room_test_hook;

        template<class X>
        struct PoolMade {
            using type = X;
        };

        template<class X>
        struct PoolMade<task<X>> {
            using type = X;
        };

        template<class X>
        inline constexpr bool pool_is_expected = false;

        template<class V, class E>
        inline constexpr bool pool_is_expected<expected<V, E>> = true;

        // The text of a maker's error: its message(), as the library's errors have it
        template<class E>
        string pool_detail(const E& e) {
            if constexpr (requires { string(e.message()); }) {
                return string(e.message());
            } else {
                return string();
            }
        }

        // A made resource, or why not, from what the maker gave
        template<class T, class X>
        expected<T, pool_error> pool_result(X&& x) {
            if constexpr (pool_is_expected<std::remove_cvref_t<X>>) {
                if (!x) {
                    return unexpected(pool_error(pool_error::reason::failed, pool_detail(x.error())));
                }
                return expected<T, pool_error>(std::in_place, std::move(*x));
            } else {
                return expected<T, pool_error>(std::in_place, std::forward<X>(x));
            }
        }

        // The maker called: a function, or a coroutine function whose task is
        // awaited; an exception is a failure with its what()
        template<class T, class F>
        task<expected<T, pool_error>> pool_make(F& f) {
            using R = std::remove_cvref_t<std::invoke_result_t<F&>>;
            try {
                if constexpr (!std::is_same_v<typename PoolMade<R>::type, R>) {
                    co_return pool_result<T>(co_await f());
                } else {
                    co_return pool_result<T>(f());
                }
            } catch (const std::exception& e) {
                co_return unexpected(pool_error(pool_error::reason::failed, string(e.what())));
            } catch (...) {
                co_return unexpected(pool_error(pool_error::reason::failed));
            }
        }

        template<class T>
        struct PoolState {
            struct Idle {
                T value;
                time_point made;
                time_point returned;
            };

            // A get waiting for a resource or a permit: a task's frame or,
            // with a timeout, a signal the grant closes, which the get's
            // select waits on beside the timeout (the semaphore's signal:
            // a flag and one slot for the select's waiter; fix-async-m M5,
            // it was a channel's whole state, 720 bytes a timed wait). The
            // grant hands it an idle resource (a return passes its resource
            // on, its permit with it) or a bare permit (a resource dropped:
            // the waiter makes one), or the close
            struct Waiter {
                enum State : int { Waiting, Granted, Cancelled };

                void wake(WakeBatch& batch) {
                    if (tracked_ptr<FrameWord> f = frame) {
                        frame = nullptr;   // before the frame is handed over
                        batch.add(std::move(f));
                    } else {
                        signal.close();
                    }
                }

                std::atomic<int> state = {Waiting};
                tracked_ptr<FrameWord> frame;
                SemaphoreSignal signal;              // a timed get's, closed by the grant
                optional<Idle> handed;               // written by the grant before its state
                tracked_ptr<Waiter> next;
            };

            // What a get found under the lock
            enum class Took : uint8_t { idle, permit, closed, queued };

            // What a get drops, destroyed by the caller once the lock is
            // free (a destructor of T may block, closing a socket, or use
            // the pool): the expired resources moved out of the idle list,
            // and the list itself when a move of T threw in it (made only
            // then: nothing on the path that throws nothing). The
            // exception, destroyed under the lock: a resource whose own
            // move threw half-way, where the throw left it (a growth of the
            // list that throws leaves what it moved over in the buffer made
            // before the lock, destroyed after it: put)
            struct Dropped {
                vector<T> values;
                optional<vector<Idle>> list;
                size_t need = 0;   // the room `values` wants for the expired, found under the lock: made after it (RULES 3.8), and the hold taken again
            };

            // A growth of the idle list moves its resources with
            // move_if_noexcept (_keep_locked, as vector.h's _relocate): only
            // a move-only T whose move may throw can leave some of them
            // moved from
            static constexpr bool GrowthMayLeaveShells = !std::is_nothrow_move_constructible_v<Idle> && !std::is_copy_constructible_v<Idle>;

            PoolState(function<task<expected<T, pool_error>>()> make, function<bool(T&)> check, const pool_options& o)
            : make(std::move(make))
            , check(std::move(check))
            , options(o)
            , free(o.max_size) {
            }

            // The time now, when a limit of the options needs it (the epoch
            // otherwise: no clock read on a pool without times)
            SGCL_INLINE_HOT time_point now() const noexcept {
                return timed ? clock::now() : time_point();
            }

            SGCL_INLINE_HOT bool expired(time_point made, time_point returned, time_point now) const noexcept {
                return (options.max_lifetime > duration::zero() && now - made >= options.max_lifetime)
                    || (options.max_idle_time > duration::zero() && now - returned >= options.max_idle_time);
            }

            // Under the lock: the newest idle resource still within its
            // times into `got`, the expired ones moved to `dropped`; or
            // nothing done (nullopt) when `dropped` has less room than the
            // expired take, the room wanted in dropped->need: no managed
            // memory is allocated under this lock, which a lease's end in
            // a sweep takes (RULES 3.8, DESIGN 686), so the caller makes
            // it after the lock and takes the lock again. A move of T that
            // throws (exception policy: the pool stays whole, the
            // resources moved are lost): among the expired ones, or in the
            // erase that moves the rest down, the idle list is dropped whole
            // into `dropped` (what the throw left in it may be moved from);
            // the one being taken out is dropped from the list; each counted
            // off the live ones, and the throw goes on. The caller's lock is
            // a guard, the caller's permit its own to give back
            SGCL_INLINE_HOT optional<bool> _pop_locked(optional<Idle>& got, Dropped* dropped, time_point now) {
                if (timed && !idle.empty()) {
                    size_t k = 0;
                    while (k < idle.size() && expired(idle[k].made, idle[k].returned, now)) {
                        ++k;
                    }
                    if (k) {
                        if (dropped->values.capacity() - dropped->values.size() < k) {
                            dropped->need = dropped->values.size() + k;   // the room made after the lock: no growth in the loop below either (a relocation of a move-only T whose move throws would destroy resources under the lock)
                            return nullopt;
                        }
                        size_t moved = 0;
                        try {
                            for (; moved < k; ++moved) {
                                dropped->values.push_back(std::move(idle[moved].value));
                            }
                            idle.erase(idle.begin(), idle.begin() + k);   // the oldest, at the front: a move of the rest, on an expiry only
                        } catch (...) {
                            _drop_idle_locked(moved, dropped->list);   // the moved ones are the caller's count (dropped->values)
                            throw;
                        }
                        idle_count.store(idle.size(), std::memory_order_relaxed);
                    }
                }
                if (idle.empty()) {
                    return false;
                }
                try {
                    got.emplace(std::move(idle.back()));
                } catch (...) {
                    idle.pop_back();   // moved from half-way: never handed out
                    idle_count.store(idle.size(), std::memory_order_relaxed);
                    live.fetch_sub(1, std::memory_order_relaxed);
                    throw;
                }
                idle.pop_back();
                idle_count.store(idle.size(), std::memory_order_relaxed);
                return true;
            }

            // A get without a wait, one hold of the lock: closed; a permit
            // and the newest idle resource; a permit alone (one to make); or
            // nothing free, or others waiting before it. With `w`, a get that
            // cannot be served is put on the list in the same hold
            SGCL_INLINE_HOT Took take(optional<Idle>& got, const tracked_ptr<Waiter>* w = nullptr) {
                if (timed) [[unlikely]] {
                    return _take_timed(got, w);
                }
                std::lock_guard<sgcl::detail::ParkLock> guard(lock);
                return *_take_locked(got, w, nullptr, time_point());   // without `dropped` it never asks for room
            }

            // A timed pool's get: when the expired resources want more room
            // than `dropped` has, the room is made after the lock and the
            // get starts again (the room's growth is the rare path: the
            // expired ones of one hold, once)
            SGCL_NOINLINE Took _take_timed(optional<Idle>& got, const tracked_ptr<Waiter>* w) {
                Dropped dropped;
                time_point now = this->now();
                optional<Took> r;
                try {
                    for (;;) {
                        {
                            std::lock_guard<sgcl::detail::ParkLock> guard(lock);
                            r = _take_locked(got, w, &dropped, now);
                        }
                        if (r) {
                            break;
                        }
                        _make_room(dropped.values, dropped.need);
                    }
                } catch (...) {
                    live.fetch_sub(dropped.values.size(), std::memory_order_relaxed);
                    throw;
                }
                live.fetch_sub(dropped.values.size(), std::memory_order_relaxed);
                return *r;
            }

            // Room for n in a list the pool fills under its lock, made
            // before the lock is taken (RULES 3.8): the one place the pool
            // allocates for its lists, out of line, the tests' hook first
            template<class V>
            SGCL_NOINLINE static void _make_room(V& v, size_t n) {
                if (auto hook = pool_room_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook();
                }
                v.reserve(n);
            }

            // Under the lock; nullopt when `dropped` wants room for the
            // expired (_pop_locked): nothing changed, the permit back
            SGCL_INLINE_HOT optional<Took> _take_locked(optional<Idle>& got, const tracked_ptr<Waiter>* w, Dropped* dropped, time_point now) {
                if (closed.load(std::memory_order_relaxed)) {
                    return Took::closed;
                }
                if (head || free == 0) {
                    if (w) {
                        if (queued >= sweep_at) {
                            _sweep_locked();
                        }
                        if (tail) {
                            tail->next = *w;
                        } else {
                            head = *w;
                        }
                        tail = *w;
                        ++queued;
                    }
                    return Took::queued;
                }
                --free;
                try {
                    optional<bool> popped = _pop_locked(got, dropped, now);
                    if (!popped) {
                        ++free;   // room for the expired first: the get starts again
                        return nullopt;
                    }
                    return *popped ? Took::idle : Took::permit;
                } catch (...) {
                    ++free;   // the permit back: the get ends with the throw
                    throw;
                }
            }

            // Under the lock: the waiters that timed out (Cancelled) taken off
            // the list, once it holds sweep_at entries; then sweep_at twice
            // what is left (64 at least), the timers' rule (timer.h: _push).
            // A get with a timeout that a held lease never answers leaves its
            // waiter here until a grant passes it; a pool kept exhausted
            // gained one per get. Amortized constant per get
            void _sweep_locked() noexcept {
                tracked_ptr<Waiter> prev;
                for (tracked_ptr<Waiter> w = head; w;) {
                    tracked_ptr<Waiter> next = w->next;
                    if (w->state.load(std::memory_order_acquire) == Waiter::Cancelled) {
                        if (prev) {
                            prev->next = next;
                        } else {
                            head = next;
                        }
                        if (tail == w) {
                            tail = prev;
                        }
                        w->next = nullptr;
                        --queued;
                    } else {
                        prev = w;
                    }
                    w = next;
                }
                sweep_at = queued * 2 > SweepMin ? queued * 2 : SweepMin;
            }

            static constexpr size_t SweepMin = 64;

            // With a permit held: the newest idle resource, or nothing. A
            // move of T that throws gives the permit back (the get that held
            // it ends with the throw)
            bool pop(optional<Idle>& got) {
                if (idle_count.load(std::memory_order_relaxed) == 0) {
                    return false;   // a look without the lock: one returned a moment ago is made anew, as one returned a moment later would be
                }
                Dropped dropped;
                time_point now = this->now();
                optional<bool> r;
                try {
                    for (;;) {
                        {
                            std::lock_guard<sgcl::detail::ParkLock> guard(lock);
                            r = _pop_locked(got, timed ? &dropped : nullptr, now);
                        }
                        if (r) {
                            break;
                        }
                        _make_room(dropped.values, dropped.need);   // room for the expired, after the lock: then again
                    }
                } catch (...) {
                    live.fetch_sub(dropped.values.size(), std::memory_order_relaxed);
                    release_permit();
                    throw;
                }
                live.fetch_sub(dropped.values.size(), std::memory_order_relaxed);
                return *r;
            }

            // Under the lock: the first waiter not cancelled, granted (its
            // state set after what it is handed), or nothing. The resource
            // is moved into the waiter while it is still first on the list:
            // a move of T that throws loses the resource and no waiter (the
            // caller's catch gives the permit back, which grants it)
            tracked_ptr<Waiter> _grant_locked(optional<Idle>& give) {
                while (head) {
                    tracked_ptr<Waiter> w = head;
                    if (give) {
                        w->handed.emplace(std::move(*give));
                    }
                    head = w->next;
                    if (!head) {
                        tail = nullptr;
                        sweep_at = SweepMin;   // the list empty: the bar of a burst of waits does not stay
                    }
                    w->next = nullptr;
                    --queued;
                    int e = Waiter::Waiting;
                    if (w->state.compare_exchange_strong(e, Waiter::Granted, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        give.reset();
                        return w;
                    }
                    if (w->handed) {
                        try {
                            give.emplace(std::move(*w->handed));   // a timed-out waiter's: back to the next one
                        } catch (...) {
                            w->handed.reset();   // lost, destroyed now rather than with the waiter
                            throw;
                        }
                        w->handed.reset();
                    }
                }
                return nullptr;
            }

            // A waiter woken after the lock; quietly, as a lease's end throws
            // nothing (a task woken where the workers cannot start runs at
            // the next start)
            SGCL_INLINE_HOT static void _wake(const tracked_ptr<Waiter>& w) {
                if (w) {
                    QuietWakes quiet;
                    WakeBatch batch;
                    w->wake(batch);
                    batch.flush();
                }
            }

            // A resource back from its lease. The common return, in the
            // caller (RULES 5, Inline: one per operation): nobody waiting,
            // the pool open, the resource within its times and room for it
            // in the idle list, it is moved into the list in one hold of the
            // lock; a move of T that throws there leaves the list and the
            // counts as they were (the vector constructs the new element in
            // place) and comes out to the lease, which gives the permit back
            // (lease::_give_back). Anything else: _put_slow, in the same
            // hold (a hand-over to a waiter takes the lock once, as before)
            SGCL_INLINE_HOT void put(T&& value, time_point made) {
                time_point now = this->now();
                lock.lock();
                if (!head && idle.size() < idle.capacity() && idle.size() < options.max_idle && !closed.load(std::memory_order_relaxed) && !(timed && expired(made, now, now))) [[likely]] {
                    std::lock_guard<sgcl::detail::ParkLock> guard(lock, std::adopt_lock);
                    idle.emplace_back(std::move(value), made, now);
                    idle_count.store(idle.size(), std::memory_order_relaxed);
                    ++free;
                    return;
                }
                // rules-lint: ok the hold passes to _put_slow, whose adopting guard lets it go before _put_grown takes the lock again
                _put_slow(std::move(value), made, now);
            }

            // A return the common one does not take, entered with the lock
            // held: handed to the first waiter (its permit with it), kept
            // idle in a list that grows, or dropped (closed, too old,
            // max_idle reached) and its permit given back. The value is
            // moved once, under that hold; every hold of the lock is a
            // guard: a move of T that throws (out of the lease, into a
            // waiter, into the idle list) leaves the lock free and the list
            // of waiters whole (the idle list too, but after a growth:
            // _keep_locked), and comes out to the lease, which gives the
            // permit back
            // (lease::_give_back); what is dropped is destroyed after the
            // lock. A full idle list grows into a buffer made before the
            // lock (RULES 3.8: a lease's end in a sweep takes this lock, and
            // an allocation under it at the memory ceiling would wait for
            // that sweep): the hold that finds it full lets go, the buffer
            // is made, and the return starts again
            SGCL_NOINLINE void _put_slow(T&& value, time_point made, time_point now) {
                optional<Idle> give;
                optional<vector<Idle>> gone;   // the idle list, dropped by a throw in its growth (_keep_locked)
                tracked_ptr<Waiter> woken;
                size_t room;
                {
                    std::lock_guard<sgcl::detail::ParkLock> guard(lock, std::adopt_lock);   // the hold put() took
                    give.emplace(Idle{std::move(value), made, now});
                    room = _put_locked(give, made, now, gone, woken, nullptr);
                }
                if (room) [[unlikely]] {
                    _put_grown(give, made, now, gone, woken, room);
                }
                if (give) {
                    live.fetch_sub(1, std::memory_order_relaxed);
                    give.reset();   // destroyed after the lock
                }
                _wake(woken);
            }

            // A return into a full idle list: the larger list made before
            // each hold, until a hold takes the return without wanting more
            // room; out of line, so that the common return pays nothing for
            // the buffer (RULES 5: a named object with a destructor on the
            // deep path goes to a function of its own)
            SGCL_NOINLINE void _put_grown(optional<Idle>& give, time_point made, time_point now, optional<vector<Idle>>& gone, tracked_ptr<Waiter>& woken, size_t room) {
                vector<Idle> grown;   // after the growth the old buffer, destroyed after the lock
                while (room) {
                    _make_room(grown, room);
                    std::lock_guard<sgcl::detail::ParkLock> guard(lock);
                    room = _put_locked(give, made, now, gone, woken, &grown);
                }
            }

            // Under the lock, the return decided: handed to the first
            // waiter, kept idle, or to drop (left in `give`, its permit given
            // back); or nothing done, when the idle list is full and `grown`
            // (made before the lock, or none) has no room more than it: the
            // room wanted (twice the list, 4 at least, max_idle at most)
            SGCL_INLINE_HOT size_t _put_locked(optional<Idle>& give, time_point made, time_point now, optional<vector<Idle>>& gone, tracked_ptr<Waiter>& woken, vector<Idle>* grown) {
                if (!closed.load(std::memory_order_relaxed) && !(timed && expired(made, now, now))) {
                    if (head) {
                        woken = _grant_locked(give);
                    }
                    if (give) {   // no waiter, or every waiter had timed out (none granted: woken null)
                        if (idle.size() == idle.capacity() && idle.size() < options.max_idle && !(grown && grown->capacity() > idle.size())) [[unlikely]] {
                            size_t n = idle.size() * 2 > 4 ? idle.size() * 2 : 4;
                            return n < options.max_idle ? n : options.max_idle;
                        }
                        _keep_locked(give, gone, grown);
                    }
                }
                if (give) {   // dropped: closed, too old, or past max_idle
                    optional<Idle> none;
                    woken = _grant_locked(none);   // the permit to a waiter, which makes one
                    if (!woken) {
                        ++free;
                    }
                }
                return 0;
            }

            // Under the lock: an idle resource kept with its permit freed
            // (`give` emptied), or left in `give` past max_idle, to drop. A
            // move of T that throws goes on to the lease
            // (lease::_give_back). Into the room the list has, it leaves
            // the list as it was (the vector constructs the new element in
            // place). A full list grows into `grown`, the buffer the caller
            // made before the lock (_put_locked): its resources moved
            // over (move_if_noexcept, as a vector's growth: a copy for a
            // copyable T whose move may throw), the buffers swapped, the old
            // one left in `grown` for the caller to destroy after the lock.
            // A move that throws there (a move-only T) may leave the list's
            // resources moved from: the list is dropped whole into `gone`,
            // the ones moved over already with `grown`, all destroyed by the
            // caller after the lock. A copy that throws leaves the list
            // whole and loses the resource returned
            SGCL_INLINE_HOT void _keep_locked(optional<Idle>& give, optional<vector<Idle>>& gone, vector<Idle>* grown) {
                if (idle.size() < options.max_idle) {
                    if (idle.size() == idle.capacity()) [[unlikely]] {
                        try {
                            for (Idle& i : idle) {
                                grown->push_back(std::move_if_noexcept(i));   // within the room made before the lock (_put_locked): no allocation
                            }
                        } catch (...) {
                            if constexpr (GrowthMayLeaveShells) {
                                _drop_idle_locked(0, gone);
                            }
                            throw;
                        }
                        swap(idle, *grown);
                    }
                    idle.push_back(std::move(*give));
                    give.reset();
                    idle_count.store(idle.size(), std::memory_order_relaxed);
                    ++free;
                }
            }

            // Under the lock, after a move of T threw in the idle list: the
            // list dropped whole into `gone` (made here), which the caller
            // destroys after the lock; its resources counted off the live
            // ones but the first `shells`, moved out already and counted by
            // the caller. Idle resources hold no permit: none is given back
            void _drop_idle_locked(size_t shells, optional<vector<Idle>>& gone) noexcept {
                live.fetch_sub(idle.size() - shells, std::memory_order_relaxed);
                gone.emplace();
                swap(*gone, idle);
                idle_count.store(0, std::memory_order_relaxed);
            }

            // A permit given back without a resource (a discard, a failed
            // make or check): to the first waiter, which makes one, or free
            void release_permit() {
                optional<Idle> none;
                tracked_ptr<Waiter> woken;
                {
                    std::lock_guard<sgcl::detail::ParkLock> guard(lock);
                    woken = _grant_locked(none);
                    if (!woken) {
                        ++free;
                    }
                }
                _wake(woken);
            }

            void close() noexcept {
                vector<Idle> gone;
                tracked_ptr<Waiter> waiters;
                {
                    std::lock_guard<sgcl::detail::ParkLock> guard(lock);
                    if (closed.exchange(true, std::memory_order_acq_rel)) {
                        return;
                    }
                    swap(gone, idle);
                    idle_count.store(0, std::memory_order_relaxed);
                    waiters = std::move(head);
                    head = nullptr;
                    tail = nullptr;
                    queued = 0;
                    sweep_at = SweepMin;
                }
                live.fetch_sub(gone.size(), std::memory_order_relaxed);
                // Every waiter woken, to see the close, quietly (as _wake): a
                // wake that cannot start the workers queues its task for
                // their next start and throws nothing. A throw ended the
                // walk: the waiters after it, unlinked already, were never
                // granted nor woken, and an untimed get waited on a closed
                // pool for good (and a batch that flushed when full lost the
                // frame being added)
                QuietWakes quiet;
                WakeBatch batch;
                while (waiters) {
                    tracked_ptr<Waiter> next = waiters->next;
                    waiters->next = nullptr;
                    int e = Waiter::Waiting;
                    if (waiters->state.compare_exchange_strong(e, Waiter::Granted, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        waiters->wake(batch);
                    }
                    waiters = std::move(next);
                }
                batch.flush();
            }

            function<task<expected<T, pool_error>>()> make;
            function<bool(T&)> check;
            const pool_options options;
            const bool timed = options.max_lifetime > duration::zero() || options.max_idle_time > duration::zero();
            sgcl::detail::ParkLock lock;
            size_t free;                         // under the lock: permits not out (max_size less the leases and the makes)
            tracked_ptr<Waiter> head, tail;      // under the lock: the gets waiting, in their order
            size_t queued = 0;                   // under the lock: the entries of the list, the timed-out ones too
            size_t sweep_at = SweepMin;          // under the lock: the length at which the timed-out are swept out (_sweep_locked)
            vector<Idle> idle;                   // under the lock: the oldest returned at the front; a stack at its end (a deque dropped its block whenever it became empty, an allocation per get of one resource)
            std::atomic<size_t> idle_count = {0};
            std::atomic<size_t> live = {0};      // resources made and not dropped
            std::atomic<bool> closed = {false};
        };
    }

    namespace detail {
        struct PoolAccess;
    }

    template<class T>
    class pool {
        using State = detail::PoolState<T>;

    public:
        using value_type = T;
        class lease;

        // A pool of what make() gives: T, expected<T, E>, or a task of
        // either (a coroutine function); a failure (an error, an exception)
        // is the get's pool_error. check, if given, is asked of an idle
        // resource before it is handed out: false drops it
        template<class F>
        explicit pool(F make, pool_options options = {})
        : pool(std::move(make), function<bool(T&)>(), options) {
        }

        template<class F>
        pool(F make, function<bool(T&)> check, pool_options options = {})
        : _s(make_tracked<State>(_maker(std::move(make)), std::move(check), _checked(options))) {
        }

        pool(const pool&) noexcept = default;
        pool(pool&&) noexcept = default;
        pool& operator=(const pool&) noexcept = default;
        pool& operator=(pool&&) noexcept = default;

        // The same pool: the same state
        SGCL_INLINE_HOT friend bool operator==(const pool& a, const pool& b) noexcept {
            return a._s == b._s;
        }

        // A resource: an idle one, or a new one while fewer than max_size are
        // out, else the wait for a lease to come back (in order). An
        // operation: `co_await p.get()` in a task (the get's task awaited),
        // `p.get().wait()` on a thread (the lease moved out of the task, a
        // value of its own). With a timeout, pool_error timed_out when none
        // came in it
        SGCL_INLINE_HOT auto get() const {
            return _operation(duration::zero());
        }

        SGCL_INLINE_HOT auto get(duration timeout) const {
            return _operation(timeout > duration::zero() ? timeout : duration(std::chrono::nanoseconds(1)));
        }

        // Ends the pool: the idle resources dropped, every get after it and
        // every get waiting gives pool_error closed; a lease out drops its
        // resource when it ends
        void close() const noexcept {
            ::sgcl::detail::nonnull(_s)->close();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return ::sgcl::detail::nonnull(_s)->closed.load(std::memory_order_acquire);
        }

        // The resources alive: out and idle
        SGCL_INLINE_HOT size_t size() const noexcept {
            return ::sgcl::detail::nonnull(_s)->live.load(std::memory_order_relaxed);
        }

        // The idle resources
        SGCL_INLINE_HOT size_t idle() const noexcept {
            return ::sgcl::detail::nonnull(_s)->idle_count.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT const pool_options& options() const noexcept {
            return ::sgcl::detail::nonnull(_s)->options;
        }

        // A resource out of the pool: given back when the lease ends, unless
        // discarded. Move-only; a moved-from lease holds nothing
        class lease {
        public:
            SGCL_INLINE_HOT lease(lease&& o) noexcept(std::is_nothrow_move_constructible_v<T>)
            : _s(std::move(o._s))
            , _value(std::move(o._value))
            , _made(o._made) {
                o._s = nullptr;
                o._value.reset();
            }

            lease& operator=(lease&& o) {
                if (this != &o) {
                    _give_back();
                    _s = std::move(o._s);
                    _value = std::move(o._value);
                    _made = o._made;
                    o._s = nullptr;
                    o._value.reset();
                }
                return *this;
            }

            lease(const lease&) = delete;
            lease& operator=(const lease&) = delete;

            // Run by the sweep (a lease in an abandoned frame or in garbage):
            // a pool that dies with the lease is left alone (README, rule 5),
            // the resource destroyed with the lease. To a pool that lives on
            // a resource that may hold a tracked word is not given back: the
            // lease held the only reference to it, so what it reaches may die
            // in the same sweep, and the pool would hand out a destroyed
            // object (DESIGN 676). It is dropped there and then, its permit
            // given back, as discard() does; a resource of plain data goes
            // back to the pool
            SGCL_INLINE_HOT ~lease() {
                if (::sgcl::detail::sweeps_destroying.load(std::memory_order_relaxed)) [[unlikely]] {   // a sweep runs destructors: maybe this one (thread.h: dies_in_sweep)
                    _end_in_sweep();
                } else {
                    _give_back();
                }
            }

            SGCL_INLINE_HOT T& operator*() noexcept {
                return *_value;
            }

            SGCL_INLINE_HOT T* operator->() noexcept {
                return &*_value;
            }

            SGCL_INLINE_HOT const T& operator*() const noexcept {
                return *_value;
            }

            SGCL_INLINE_HOT const T* operator->() const noexcept {
                return &*_value;
            }

            // Whether the lease holds a resource
            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_value;
            }

            // The resource is broken: dropped at once, not given back; its
            // place in the pool freed
            void discard() {
                if (_s && _value) {
                    _value.reset();
                    ::sgcl::detail::nonnull(_s)->live.fetch_sub(1, std::memory_order_relaxed);
                    tracked_ptr<State> s = std::move(_s);
                    _s = nullptr;
                    s->release_permit();
                }
            }

            // When the resource was made
            SGCL_INLINE_HOT time_point made() const noexcept {
                return _made;
            }

        private:
            friend class pool;

            // Every get's lease, with the get's permit held and its resource
            // counted alive. T's move that throws loses the resource and
            // gives the permit back, as _give_back does; the lease is never
            // made, so no destructor acts on its word (the handler reads the
            // parameter alone)
            SGCL_INLINE_HOT lease(const tracked_ptr<State>& s, T&& value, time_point made) noexcept(std::is_nothrow_move_constructible_v<T>)
            try
            : _s(s)
            , _value(std::in_place, std::move(value))
            , _made(made) {
            } catch (...) {
                s->live.fetch_sub(1, std::memory_order_relaxed);
                s->release_permit();
            }   // the throw goes on

            // The resource back to the pool, the lease left holding nothing
            // (its word to the state is cleared by whoever comes next: the
            // destructor's member, or the assignment that overwrites it)
            SGCL_INLINE_HOT void _give_back() noexcept {
                if (State* s = ::sgcl::detail::load_plain(_s); s && _value) {   // the lease's own word: no other thread writes it while this one ends it
                    try {
                        s->put(std::move(*_value), _made);
                    } catch (...) {
                        // T's move threw: the resource is lost, its permit given back
                        s->live.fetch_sub(1, std::memory_order_relaxed);
                        s->release_permit();
                    }
                    _value.reset();
                }
            }

            // The end while some sweep runs destructors. On a thread of that
            // sweep: nothing for a pool dying with the lease (if_alive()
            // without the copy); to a live pool, a resource that may hold a
            // tracked word dropped (destroyed in place, its place and its
            // permit freed: a waiter makes a new one), the pool's counters
            // and waiters touched as discard() touches them, the words of the
            // lease only read (README, rule 5); a resource of plain data
            // given back. On any other thread the ordinary end
            SGCL_NOINLINE void _end_in_sweep() noexcept {
                State* s = _s.get();
                if (detail::dies_in_sweep_slow(s)) {
                    return;
                }
                if constexpr (::sgcl::detail::TypeInfo<T>::MayContainTracked) {
                    if (::sgcl::detail::sweeping && s && _value) {
                        _value.reset();
                        s->live.fetch_sub(1, std::memory_order_relaxed);
                        s->release_permit();   // its wake quiet (State::_wake), as in _give_back
                        return;
                    }
                }
                _give_back();
            }

            tracked_ptr<State> _s;
            optional<T> _value;
            time_point _made;
        };

    private:
        template<class F>
        static function<task<expected<T, pool_error>>()> _maker(F f) {
            return function<task<expected<T, pool_error>>()>([f = std::move(f)]() mutable {
                return detail::pool_make<T>(f);
            });
        }

        static const pool_options& _checked(const pool_options& o) {
            if (o.max_size == 0) {
                throw invalid_argument("sgcl::async::pool: max_size 0");
            }
            return o;
        }

        // A lease made where it is to live, the result of a get (its
        // expected, the awaiter's), by this conversion: no lease made and
        // moved in between (a move copies the word of the state and clears
        // the source's)
        struct Given {
            const tracked_ptr<State>& s;
            typename State::Idle& got;

            SGCL_INLINE_HOT operator lease() && noexcept(std::is_nothrow_move_constructible_v<T>) {
                return lease(s, std::move(got.value), got.made);
            }
        };

        // Carried out at once, as the module's operations are: `this`, the
        // handle, is what they capture (a copy of the tracked word in each
        // form was a third of a get of an idle resource)
        auto _operation(duration timeout) const {
            return detail::either([this, timeout] { return get_op(_s, timeout); },
                                  [this, timeout]() -> expected<lease, pool_error> {
                                      optional<typename State::Idle> got;
                                      switch (_fast(_s, got)) {
                                          case Fast::got: return Given{_s, *got};
                                          case Fast::closed: return unexpected(pool_error(pool_error::reason::closed));
                                          case Fast::wait: return std::move(_get(_s, timeout, false).wait());
                                          case Fast::make: break;
                                      }
                                      return std::move(_get(_s, timeout, true).wait());
                                  });
        }

        // The awaiter of `co_await p.get()`: the get without a wait done in
        // await_ready, no task made; the get's task only for a wait or a make
        class get_op {
        public:
            SGCL_INLINE_HOT get_op(const tracked_ptr<State>& s, duration timeout) noexcept
            : _s(s)
            , _timeout(timeout) {
            }

            SGCL_INLINE_HOT bool await_ready() {
                optional<typename State::Idle> got;
                switch (_fast(_s, got)) {
                    case Fast::got: _ready.emplace(Given{_s, *got}); return true;
                    case Fast::closed: _ready.emplace(unexpected(pool_error(pool_error::reason::closed))); return true;
                    case Fast::wait: _slow.emplace(_get(_s, _timeout, false)); return false;
                    case Fast::make: break;
                }
                _slow.emplace(_get(_s, _timeout, true));
                return false;
            }

            template<class P>
            SGCL_INLINE_HOT std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) {   // the task's own: it may start by a transfer (coroutine.h: task::awaiter)
                return _slow->operator co_await().await_suspend(h);
            }

            SGCL_INLINE_HOT expected<lease, pool_error> await_resume() {
                if (_ready) {
                    return std::move(*_ready);
                }
                return _slow->operator co_await().await_resume();
            }

        private:
            tracked_ptr<State> _s;
            duration _timeout;
            optional<expected<lease, pool_error>> _ready;
            optional<task<expected<lease, pool_error>>> _slow;
        };

        // What the get without a wait found: an idle resource that passed
        // the check (a permit held), the pool closed, no permit free now, or
        // a permit and no idle resource (one to make)
        enum class Fast : uint8_t { got, closed, wait, make };

        using Took = typename State::Took;
        using Waiter = typename State::Waiter;

        // One hold of the pool's lock: the permit and the idle resource
        // together
        SGCL_INLINE_HOT static Fast _fast(const tracked_ptr<State>& s, optional<typename State::Idle>& got) {
            switch (s->take(got)) {
                case Took::closed: return Fast::closed;
                case Took::queued: return Fast::wait;
                case Took::permit: return Fast::make;
                case Took::idle: break;
            }
            return _healthy(s, got) ? Fast::got : Fast::make;
        }

        // With a permit held and `got` an idle resource: true when it passes
        // the check, or another idle one does; false for none (one to make).
        // What the check throws comes out, the resource dropped and the
        // permit given back. A pool without a check answers in the caller
        SGCL_INLINE_HOT static bool _healthy(const tracked_ptr<State>& s, optional<typename State::Idle>& got) {
            if (!s->check) [[likely]] {
                return true;
            }
            return _checked_healthy(s, got);
        }

        SGCL_NOINLINE static bool _checked_healthy(const tracked_ptr<State>& s, optional<typename State::Idle>& got) {
            for (;;) {
                bool healthy;
                try {
                    healthy = s->check(got->value);
                } catch (...) {
                    got.reset();
                    s->live.fetch_sub(1, std::memory_order_relaxed);
                    s->release_permit();
                    throw;
                }
                if (healthy) {
                    return true;
                }
                got.reset();
                s->live.fetch_sub(1, std::memory_order_relaxed);
                if (!s->pop(got)) {
                    return false;
                }
            }
        }

        // The wait of a task on the pool's list: the waiter put on it in the
        // same hold of the lock that found nothing free, with the task's
        // frame in it; nothing of the awaiter is written past the push
        struct Enqueue {
            State* s;
            tracked_ptr<Waiter> w;
            optional<typename State::Idle>* got;
            Took r = Took::queued;

            SGCL_INLINE_HOT bool await_ready() const noexcept {
                return false;
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                w->frame = detail::frame_of(h);
                Took t = s->take(*got, &w);
                if (t == Took::queued) {
                    return true;
                }
                w->frame = nullptr;
                r = t;
                return false;
            }

            SGCL_INLINE_HOT Took await_resume() const noexcept {
                return r;
            }
        };

        // A waiter on the list whose get ends with a throw before its wait
        // (the timeout's timer could not be armed): cancelled, swept from
        // the list later; or, granted meanwhile, what the grant handed it
        // given back, as a lease's end gives it back: the resource with its
        // permit, or the bare permit. Left on the list, the next grant went
        // to it, and the resource and the permit were lost for good. After
        // the close, a resource handed before it is dropped, as the get
        // that waits drops it
        static void _abandon(State& s, const tracked_ptr<Waiter>& w) noexcept {
            int e = Waiter::Waiting;
            if (w->state.compare_exchange_strong(e, Waiter::Cancelled, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return;
            }
            if (s.closed.load(std::memory_order_acquire)) {
                if (w->handed) {
                    w->handed.reset();
                    s.live.fetch_sub(1, std::memory_order_relaxed);
                }
                return;
            }
            if (!w->handed) {
                s.release_permit();
                return;
            }
            try {
                s.put(std::move(w->handed->value), w->handed->made);
            } catch (...) {   // T's move threw: the resource lost, its permit given back (lease::_give_back)
                s.live.fetch_sub(1, std::memory_order_relaxed);
                s.release_permit();
            }
            w->handed.reset();
        }

        // The get that waits on the pool's list (unless `permit`: one held)
        // or makes a resource
        static task<expected<lease, pool_error>> _get(tracked_ptr<State> s, duration timeout, bool permit) {
            if (!permit) {
                optional<typename State::Idle> got;
                tracked_ptr<Waiter> w = make_tracked<Waiter>();
                Took r;
                if (timeout > duration::zero()) {
                    r = s->take(got, &w);
                    if (r == Took::queued) {
                        size_t won;
                        try {
                            won = co_await select(detail::SignalCase(w->signal, [] {}), async::timeout(timeout, [] {}));
                        } catch (...) {   // the timeout's timer not armed (the timers' thread did not start), the waiter on the list
                            _abandon(*s, w);
                            throw;
                        }
                        int e = Waiter::Waiting;
                        if (won != 0 && w->state.compare_exchange_strong(e, Waiter::Cancelled, std::memory_order_acq_rel, std::memory_order_acquire)) {
                            co_return unexpected(pool_error(pool_error::reason::timed_out));
                        }
                    }
                } else {
                    r = co_await Enqueue{s.get(), w, &got};
                }
                if (r == Took::closed) {
                    co_return unexpected(pool_error(pool_error::reason::closed));
                }
                if (r == Took::queued) {   // granted: a resource handed on, a bare permit, or the close
                    if (s->closed.load(std::memory_order_acquire)) {
                        if (w->handed) {
                            w->handed.reset();
                            s->live.fetch_sub(1, std::memory_order_relaxed);
                        }
                        co_return unexpected(pool_error(pool_error::reason::closed));
                    }
                    if (w->handed) {
                        try {
                            got.emplace(std::move(*w->handed));
                        } catch (...) {   // T's move threw: the resource lost, the permit handed with it given back
                            w->handed.reset();
                            s->live.fetch_sub(1, std::memory_order_relaxed);
                            s->release_permit();
                            throw;
                        }
                        w->handed.reset();
                        r = Took::idle;
                    } else if (s->pop(got)) {   // a throw there gives the permit back itself
                        r = Took::idle;
                    }
                }
                if (r == Took::idle && _healthy(s, got)) {
                    co_return lease(s, std::move(got->value), got->made);
                }
            }
            bool held = true;   // the permit, until the lease or the failure's release takes it over
            try {
                expected<T, pool_error> made = co_await s->make();   // the maker's failures and exceptions are its pool_error (pool_make); T's move out of the maker's task throws here
                held = false;
                if (!made) {
                    s->release_permit();
                    co_return unexpected(made.error());
                }
                s->live.fetch_add(1, std::memory_order_relaxed);
                co_return lease(s, std::move(*made), clock::now());   // made() is the program's to read, whatever the options; a throw of T's move: the lease's constructor gives the permit back
            } catch (...) {   // T's move threw: the resource lost, the permit given back
                if (held) {
                    s->release_permit();
                }
                throw;
            }
        }

        friend struct detail::PoolAccess;

        tracked_ptr<State> _s;
    };

    namespace detail {
        // The state under a pool's handle, for the tests: the entries of
        // its list of waiting gets, the timed-out ones too (the sweep keeps
        // them bounded: PoolState::_sweep_locked)
        struct PoolAccess {
            template<class T>
            static size_t queued(const pool<T>& p) noexcept {
                std::lock_guard<sgcl::detail::ParkLock> guard(p._s->lock);
                return p._s->queued;
            }

            // The length of the list at which the next sweep runs
            template<class T>
            static size_t sweep_at(const pool<T>& p) noexcept {
                std::lock_guard<sgcl::detail::ParkLock> guard(p._s->lock);
                return p._s->sweep_at;
            }
        };
    }
}
