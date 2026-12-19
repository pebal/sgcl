//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/stored_exception.h>   // traced store of a caught exception (fix-x X1)
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>

#include <atomic>
#include <cassert>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <functional>
#include <string_view>
#include <type_traits>
#include <typeinfo>     // the result's type of a call (FlightCall::type)
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // Go's golang.org/x/sync/singleflight: one call of a function per key
    // at a time. The first caller of a key runs f; every caller of the key
    // that comes before f ends waits for that call, holding no thread in a
    // task, and gets a copy of its result, or what it threw rethrown; the
    // first caller after the end runs f again. The cache stampede's cure:
    // a thousand requests for one cold entry make one fetch.
    //
    // The table is sixteen shards, each a hash table of the calls in
    // flight by their keys under a lock held for a lookup and a link or an
    // unlink, never across f (Go holds one mutex the same way; the
    // concurrent module's lock-free map cost 145 ns an insertion and an
    // erasure here, its node and its marker allocated, against 23 for the
    // core's map). A call is a small managed object: its key, the type of
    // its result, the promise its waiters wait on (made by the first
    // waiter, outside the lock, so that a call nobody joins allocates no
    // promise), and the link of its bucket: the call is its own entry,
    // made before the lock, and a growth of a shard's buckets is made
    // before the lock too, so that nothing is allocated under it (RULES
    // 3.8: the end of a call in a sweep takes it, DESIGN 686). The end of a
    // call takes its own entry out, if the key still holds it (a forget()
    // and the next call of the key are left in place), and then reads the
    // promise and sets it; a call whose runner's frame the sweep destroyed
    // (abandoned while f's task waits) is ended there the same way, its
    // waiters given an exception (DESIGN 676). The class is no template:
    // run() takes the result's type from f, and a caller whose f gives
    // another type than the call in flight for its key runs f on its own,
    // shared with nobody (a debug build asserts: it is almost surely a
    // mistake of the program's).
    namespace detail {
        // The identity of a call's result type T: the typeinfo of
        // FlightTag<T>, whose argument keeps T's const and volatile (typeid
        // of T itself drops them, so const A would join a call of A and
        // wait on a promise of its own type the end never sets), compared
        // by same_type, which names one type alike in every image of a
        // program (an address of a header constant is one per image in a
        // shared build, RULES §5)
        template<class T>
        struct FlightTag {};

        // A call in flight. Its waiters' promise is made by the first of
        // them, outside the shard's lock, and put in with a
        // compare-exchange; the end marks the call ended and then reads the
        // promise, a waiter puts it in (or reads it) and then looks at the
        // mark, both sequentially consistent, so that either the end finds
        // the promise and sets it, or the waiter sees the end and looks the
        // key up again, as a caller after the end would
        struct FlightCall {
            SGCL_INLINE_HOT FlightCall(const string& key, size_t hash, const std::type_info& type) noexcept
            : key(key)
            , hash(hash)
            , type(type) {
            }

            const string key;               // the key it runs for (read by the shard under its lock, and by an end in a sweep)
            const size_t hash;              // the key's
            const std::type_info& type;     // the result's type, typeid(FlightTag<T>): T with its const and volatile, compared by same_type (one identity across the images of a program)
            atomic<tracked_ptr<void>> done; // the PromiseState<T> of the waiters
            std::atomic<bool> ended{false};
            tracked_ptr<FlightCall> next;   // under the shard's lock: the next call of its bucket
        };

        SGCL_INLINE_HOT size_t flight_hash(const string& key) noexcept {
            return std::hash<string>{}(key);   // the string's own hash, kept with it
        }

        // A key given as a view: the same hash, of its characters
        SGCL_INLINE_HOT size_t flight_hash(std::string_view key) noexcept {
            return std::hash<string>{}(key);
        }

        // A shard: its lock, its calls in buckets (a power of two of
        // them, as many as the calls at most; a growth made before the
        // lock), a line of its own
        struct FlightShard {
            sgcl::detail::ParkLock busy;                       // a bounded spin, then a park: an exchange loop that only paused burned whole quanta past the cores (DESIGN 1123)
            size_t count = 0;                                  // under the lock: the calls linked
            dynamic_array<tracked_ptr<FlightCall>> buckets;    // under the lock
            char pad[128];

            static constexpr size_t MinBuckets = 8;

            SGCL_INLINE_HOT void lock() noexcept {
                busy.lock();
            }

            SGCL_INLINE_HOT void unlock() noexcept {
                busy.unlock();
            }

            // Under the lock: the bucket of a hash (the bits above the
            // shard's, FlightTable::shard)
            SGCL_INLINE_HOT tracked_ptr<FlightCall>& bucket(size_t hash) noexcept {
                return buckets[(hash >> 8) & (buckets.size() - 1)];
            }

            // Under the lock: the call linked for the key, or null
            SGCL_INLINE_HOT FlightCall* find(const string& key, size_t hash) noexcept {
                if (!count) {
                    return nullptr;
                }
                for (FlightCall* c = bucket(hash).get(); c; c = c->next.get()) {
                    if (c->hash == hash && c->key == key) {
                        return c;
                    }
                }
                return nullptr;
            }

            // Under the lock: the buckets one more call needs, when it
            // needs more than it and `grown` have: made by the caller
            // after the lock, the hold taken again (RULES 3.8)
            SGCL_INLINE_HOT size_t growth(const dynamic_array<tracked_ptr<FlightCall>>& grown) const noexcept {
                if (count < buckets.size() || count < grown.size()) {
                    return 0;
                }
                return buckets.size() ? buckets.size() * 2 : MinBuckets;
            }

            // Under the lock: the call linked at the front of its bucket,
            // the buckets grown first into `grown` when they are full
            // (growth, regrow)
            SGCL_INLINE_HOT void link(const tracked_ptr<FlightCall>& c, dynamic_array<tracked_ptr<FlightCall>>& grown) noexcept {
                if (count >= buckets.size()) [[unlikely]] {
                    regrow(grown);
                }
                tracked_ptr<FlightCall>& head = bucket(c->hash);
                c->next = head;
                head = c;
                ++count;
            }

            // Under the lock: the calls relinked into `grown`, made before
            // the lock with more buckets, the arrays swapped, the old one
            // left in `grown`, dropped by the caller after the lock
            SGCL_API void regrow(dynamic_array<tracked_ptr<FlightCall>>& grown) noexcept;

            // Under the lock: the call of the key out of its bucket, when
            // it is `only` (or any, for a null `only`); its link cleared
            SGCL_INLINE_HOT void unlink(std::string_view key, size_t hash, const FlightCall* only) noexcept {
                if (!count) {
                    return;
                }
                tracked_ptr<FlightCall>* at = &bucket(hash);
                while (FlightCall* c = at->get()) {
                    if (c->hash == hash && c->key == key) {
                        if (only && c != only) {
                            return;
                        }
                        tracked_ptr<FlightCall> gone = *at;   // held through the unlink
                        *at = gone->next;
                        gone->next = nullptr;
                        --count;
                        return;
                    }
                    at = &c->next;
                }
            }
        };

        struct FlightTable {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(FlightTable) == 2560);
                static_assert(alignof(FlightTable) == 8);
                static_assert(offsetof(FlightTable, shards) == 0);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            static constexpr size_t Shards = 16;
            FlightShard shards[Shards];

            SGCL_INLINE_HOT FlightShard& shard(size_t h) noexcept {
                return shards[(h ^ (h >> 17)) & (Shards - 1)];
            }
        };

        template<class X>
        struct FlightTaskValue {};

        template<class T>
        struct FlightTaskValue<task<T>> {
            using type = T;
        };

        // What a caller gets: f's result, or the result of f's task
        template<class F>
        struct FlightResultOf {
            using type = std::invoke_result_t<F&>;
        };

        template<TaskFactory F>
        struct FlightResultOf<F> {
            using type = typename FlightTaskValue<std::remove_cvref_t<std::invoke_result_t<F&>>>::type;
        };

        template<class F>
        using FlightResult = typename FlightResultOf<F>::type;

        // A caller's place: the call it runs (mine), or the promise it
        // waits on and the call it joined, or neither (f run alone: another
        // type in flight). A waiter holds the call so that a runner whose
        // frame the sweep destroys finds it alive, and its promise, even
        // after a forget() took the key's entry out (DESIGN 676)
        template<class T>
        struct FlightJoin {
            tracked_ptr<FlightCall> mine;
            tracked_ptr<PromiseState<T>> wait;
            tracked_ptr<FlightCall> joined;
        };

        // Buckets for a shard, made before its lock (FlightShard::growth):
        // the tests' hook first
        SGCL_API extern constinit std::atomic<void (*)()> flight_room_test_hook;

        SGCL_API dynamic_array<tracked_ptr<FlightCall>> flight_buckets(size_t n);

        template<class T>
        tracked_ptr<PromiseState<T>> flight_end(FlightTable& table, const tracked_ptr<FlightCall>& call) noexcept;

        template<class T>
        FlightJoin<T> flight_join(FlightTable& table, const string& key) {
            const size_t h = flight_hash(key);
            FlightShard& sh = table.shard(h);
            FlightJoin<T> j;
            tracked_ptr<FlightCall> made = make_tracked<FlightCall>(key, h, typeid(FlightTag<T>));   // the entry itself, before the lock (RULES 3.8)
            dynamic_array<tracked_ptr<FlightCall>> grown;   // buckets made before the lock when the shard's are full; the old ones after a growth, dropped after the lock
            for (;;) {
                sh.lock();
                tracked_ptr<FlightCall> c(sh.find(key, h));
                if (!c) {
                    if (size_t n = sh.growth(grown)) {
                        sh.unlock();
                        grown = flight_buckets(n);
                        continue;
                    }
                    sh.link(made, grown);
                    sh.unlock();
                    j.mine = std::move(made);
                    return j;
                }
                sh.unlock();
                if (!same_type(c->type, typeid(FlightTag<T>))) {
                    assert(false && "singleflight: a call of the key with another result type is in flight");
                    return j;
                }
                tracked_ptr<void> done = c->done.load();
                if (!done) {
                    tracked_ptr<PromiseState<T>> p = make_tracked<PromiseState<T>>();
                    p->link();
                    tracked_ptr<void> none;
                    if (c->done.compare_exchange_strong(none, p)) {
                        done = p;
                    } else {
                        done = none;   // another waiter's, it was first
                    }
                }
                if (c->ended.load()) [[unlikely]] {   // the end may not have seen the promise: the key looked up again (the end took its entry out first)
                    continue;
                }
                j.wait = done.template as<PromiseState<T>>();
                j.joined = std::move(c);
                return j;
            }
        }

        // The end of a call: its entry out of the shard if the key still
        // holds it, then the call marked ended and the promise of its
        // waiters read, to be set. The key is the call's own (in a sweep
        // the caller's may die with it)
        template<class T>
        tracked_ptr<PromiseState<T>> flight_end(FlightTable& table, const tracked_ptr<FlightCall>& call) noexcept {
            FlightShard& sh = table.shard(call->hash);
            sh.lock();
            sh.unlink(call->key, call->hash, call.get());
            sh.unlock();
            call->ended.store(true);
            return call->done.load().template as<PromiseState<T>>();
        }

        template<class T, class F>
        T flight_block(FlightTable& table, const string& key, F& f);

        // What run() returns: the operation of a call, carried out by
        // `co_await` (an awaitable itself: the join in await_ready, no
        // frame of its own; a waiter awaits the promise, the runner calls a
        // function there and then, or awaits the task of a coroutine
        // function and ends the call in await_resume, where the task's
        // result or exception arrives) or by `.wait()` on a thread. Its own
        // type rather than an operation<F> of a closure, as select's is:
        // the table and the key held once (the closure and the operation
        // around it held them three times, 62 ns a call in a task against
        // 52 for Go's Do; a call on a thread 51)
        template<class T, class F>
        class [[nodiscard]] FlightAwaiter {
            using Value = std::conditional_t<std::is_void_v<T>, char, T>;
            using PromiseAwaiter = decltype(std::declval<PromiseState<T>&>().operator co_await());

        public:
            SGCL_INLINE_HOT FlightAwaiter(const tracked_ptr<FlightTable>& table, const string& key, F f) noexcept(std::is_nothrow_move_constructible_v<F>)
            : _table(table)
            , _key(key)
            , _f(std::move(f)) {
            }

            FlightAwaiter(const FlightAwaiter&) = delete;
            FlightAwaiter& operator=(const FlightAwaiter&) = delete;

            // A runner that never ended its call: the frame awaiting f's
            // task destroyed (abandoned, by the sweep; or by its owner)
            // ends the call there, so that the next caller of the key runs
            // f again and the waiters get an exception rather than wait for
            // good (DESIGN 676)
            ~FlightAwaiter() {
                if (_j.mine.get()) [[unlikely]] {
                    _abandon();
                }
            }

            // The thread's way: blocks until the call ends, gives its result
            SGCL_INLINE_HOT T wait() && {
                assert(!detail::on_worker() && "wait() blocks the worker: co_await the flight from a task");
                return flight_block<T>(*_table, _key, _f);
            }

            bool await_ready() {
                _j = flight_join<T>(*_table, _key);
                if (_j.wait) {
                    _waiting.emplace(_j.wait->operator co_await());
                    return _waiting->await_ready();
                }
                if constexpr (TaskFactory<F>) {
                    _task.emplace(_f());
                    return false;   // the task's awaiter starts it in await_suspend, done or not
                } else {
                    try {
                        if constexpr (std::is_void_v<T>) {
                            _f();
                        } else {
                            _value.emplace(_f());
                        }
                    } catch (...) {
                        _error = std::current_exception();
                    }
                    _end();
                    return true;
                }
            }

            template<class P>
            SGCL_INLINE_HOT std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) {
                if (_waiting) {
                    if (_waiting->await_suspend(h)) {
                        return std::noop_coroutine();
                    }
                    return detail::go_on(h, detail::frame_of(h));   // ready since await_ready: counted in the worker's depth (scheduler.h: _go_on)
                }
                if constexpr (TaskFactory<F>) {
                    return _task->operator co_await().await_suspend(h);   // the task's own: it may start by a transfer (coroutine.h: task::awaiter)
                } else {
                    return h;
                }
            }

            T await_resume() {
                if (_waiting) {
                    if constexpr (std::is_void_v<T>) {
                        _waiting->await_resume();
                        return;
                    } else {
                        return T(_waiting->await_resume());
                    }
                }
                if constexpr (TaskFactory<F>) {
                    try {
                        if constexpr (std::is_void_v<T>) {
                            _task->operator co_await().await_resume();
                        } else {
                            _value.emplace(_task->operator co_await().await_resume());
                        }
                    } catch (...) {
                        _error = std::current_exception();
                    }
                    _end();
                }
                if (_error) {
                    std::rethrow_exception(_error);
                }
                if constexpr (!std::is_void_v<T>) {
                    return std::move(*_value);
                }
            }

        private:
            // The call ended: its waiters given the value or the exception.
            // The copy of the value for them may throw: they get what it
            // threw (PromiseGuard), and so does this caller, rather than
            // waiting for a promise nobody sets
            void _end() {
                if (!_j.mine) {
                    return;
                }
                tracked_ptr<PromiseState<T>> done = flight_end<T>(*_table, _j.mine);
                _j.mine = nullptr;   // ended: nothing left for the destructor
                if (done) {
                    PromiseGuard<T> guard(done);
                    if (_error) {
                        guard.set_exception(_error);
                    } else if constexpr (std::is_void_v<T>) {
                        guard.set_value();
                    } else {
                        guard.set_value(*_value);
                    }
                }
            }

            // The end of a call its runner did not end, the ordinary end:
            // out of a sweep (f's task could not be made, its throw out of
            // await_ready), or in one (the frame abandoned), where it takes
            // the shard's lock as any end does: nothing is allocated under
            // it (RULES 3.8, DESIGN 686). In a sweep, a table or a call that
            // dies in it is left alone (a call nobody else holds has no
            // waiter: a waiter holds it; the table holds every call linked),
            // the words of the dying awaiter only read (README, rule 5): the
            // key is the call's. The waiters' promise, live while the call
            // is, gets the guard's exception
            SGCL_NOINLINE void _abandon() noexcept {
                const bool swept = ::sgcl::detail::sweeps_destroying.load(std::memory_order_relaxed) && ::sgcl::detail::sweeping;
                if (swept && (detail::dies_in_sweep(_table.get()) || detail::dies_in_sweep(_j.mine.get()))) {
                    return;
                }
                tracked_ptr<PromiseState<T>> done = flight_end<T>(*_table.get(), _j.mine);
                if (!swept) {
                    _j.mine = nullptr;
                }
                if (done) {
                    PromiseGuard<T> guard(done);   // fails it: "left unset by the code that took it over"
                }
            }

            tracked_ptr<FlightTable> _table;
            string _key;
            F _f;
            FlightJoin<T> _j;
            optional<PromiseAwaiter> _waiting;
            optional<std::conditional_t<TaskFactory<F>, task<T>, char>> _task;
            optional<Value> _value;
            sgcl::detail::StoredException _error;   // traced (core/detail/stored_exception.h)
        };

        template<class T, class F>
        T flight_block(FlightTable& table, const string& key, F& f) {
            FlightJoin<T> j = flight_join<T>(table, key);
            if (j.wait) {
                if constexpr (std::is_void_v<T>) {
                    j.wait->wait();
                    return;
                } else {
                    return T(j.wait->wait());
                }
            }
            try {
                if constexpr (std::is_void_v<T>) {
                    if constexpr (TaskFactory<F>) {
                        f().wait();
                    } else {
                        f();
                    }
                    if (j.mine) {
                        if (auto done = flight_end<T>(table, j.mine)) {
                            QuietWakes quiet;   // a wake that cannot start the workers would throw and leave the waiters after it unwoken (PromiseGuard)
                            done->set_value();
                        }
                    }
                } else {
                    optional<T> v;
                    if constexpr (TaskFactory<F>) {
                        v.emplace(std::move(f().wait()));
                    } else {
                        v.emplace(f());
                    }
                    if (j.mine) {
                        if (auto done = flight_end<T>(table, j.mine)) {
                            QuietWakes quiet;
                            done->set_value(*v);   // a copy that throws, before the claim: the catch sets the exception
                        }
                    }
                    return std::move(*v);
                }
            } catch (...) {
                if (j.mine) {
                    if (auto done = flight_end<T>(table, j.mine)) {
                        QuietWakes quiet;
                        (void)done->fail(std::current_exception());   // unless set already: the move of the value returned threw after the set
                    }
                }
                throw;
            }
        }
    }

    namespace detail {
        struct FlightAccess;
    }

    // One call per key at a time: a handle, one tracked word, its copies
    // sharing the table of calls in flight
    class singleflight {
    public:
        singleflight()
        : _s(make_tracked<detail::FlightTable>()) {
        }

        // f run once for the key and its result given to every caller of
        // the key until it ends: `co_await flights.run(key, f)` in a task,
        // `flights.run(key, f).wait()` on a thread. f is a function, called
        // by the first caller where it runs, or a coroutine function whose
        // task that caller awaits; what f throws is rethrown to every
        // caller of the call. The result is a copy of f's for each
        template<class F>
        requires std::invocable<F&>
        SGCL_INLINE_HOT auto run(const string& key, F f) const {
            using T = detail::FlightResult<F>;
            static_assert(std::is_void_v<T> || std::is_copy_constructible_v<T>, "sgcl::async::singleflight: the result is copied to every caller");
            return detail::FlightAwaiter<T, F>(_s, key, std::move(f));
        }

        // The key let go of: the next run of it starts a new call; the
        // callers of the call in flight get its result still
        SGCL_INLINE_HOT void forget(string_view key) const noexcept {
            const size_t h = detail::flight_hash(key);
            detail::FlightShard& sh = _s->shard(h);
            sh.lock();
            sh.unlink(key, h, nullptr);
            sh.unlock();
        }

        SGCL_INLINE_HOT friend bool operator==(const singleflight& a, const singleflight& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::FlightAccess;

        tracked_ptr<detail::FlightTable> _s;
    };

    namespace detail {
        // The table under a handle, for the tests: the calls linked in it,
        // the call linked for a key, and the waiters of that call
        struct FlightAccess {
            SGCL_API static size_t calls(const singleflight& f) noexcept;

            // The call linked for the key, or null
            SGCL_API static tracked_ptr<FlightCall> call(const singleflight& f, const string& key) noexcept;

            // The waiters of the call linked for the key with the result
            // T: the entries on its promise's list, each a task or a thread
            // that reached its wait there (and stays counted after it has
            // left it); 0 with no such call or no waiter yet. What a test
            // waits for before it lets the call end: a caller that joined
            // it, rather than one that looks the key up after its end
            template<class T>
            static size_t waiters(const singleflight& f, const string& key) noexcept {
                tracked_ptr<FlightCall> c = call(f, key);
                if (!c || !same_type(c->type, typeid(FlightTag<T>))) {
                    return 0;
                }
                tracked_ptr<void> done = c->done.load();
                return done ? done.template as<PromiseState<T>>()->waiter_entries() : 0;
            }
        };
    }
}
