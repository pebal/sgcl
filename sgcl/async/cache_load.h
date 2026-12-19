//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/cache.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>

#include <atomic>
#include <exception>
#include <type_traits>
#include <utility>

// concurrent::cache::get_or_load, the part that needs the async module: one
// load per key at a time (singleflight's way, keyed by the cache's own Key:
// singleflight's keys are strings), the waiters awaiting the leader's
// promise, and the background load of a refresh
namespace sgcl::inline v1::concurrent::detail {
    template<class X>
    struct CacheLoadValue {
        using type = X;
    };

    template<class X>
    struct CacheLoadValue<async::task<X>> {
        using type = X;
    };

    template<class X>
    inline constexpr bool cache_load_expected = false;

    template<class V, class E>
    inline constexpr bool cache_load_expected<expected<V, E>> = true;

    template<class Key, class T, class Hash, class KeyEqual>
    struct CacheLoad<cache<Key, T, Hash, KeyEqual>> {
        using Cache = cache<Key, T, Hash, KeyEqual>;

        template<class F>
        using Loaded = std::remove_cvref_t<typename CacheLoadValue<std::remove_cvref_t<std::invoke_result_t<F&>>>::type>;

        // What the call gives: T, or the load's expected<T, E>
        template<class F>
        using Out = std::conditional_t<cache_load_expected<Loaded<F>>, Loaded<F>, T>;

        template<class F>
        struct Flight {
            async::promise<Out<F>> done;
        };

        // The end of a flight, on every path its frame can end by: the
        // load's value or error, a throw, and the frame destroyed by the
        // sweep, abandoned while it waits (DESIGN 597): the key's flight out
        // of the table, and for a refresh its count, so that the next call
        // of the key loads again instead of joining a flight nobody ends
        // (DESIGN 676). Declared before the PromiseGuard, it runs after it:
        // the waiters have their value or exception first. In the sweep a
        // cache that dies with the frame is left alone, the key read in
        // place (README, rule 5)
        struct FlightEnd {
            Cache& c;
            const Key& key;
            bool refresh;

            FlightEnd(Cache& c, const Key& key, bool refresh) noexcept
            : c(c)
            , key(key)
            , refresh(refresh) {
            }

            FlightEnd(const FlightEnd&) = delete;
            FlightEnd& operator=(const FlightEnd&) = delete;

            ~FlightEnd() {
                if (::sgcl::detail::dies_in_sweep(&c)) [[unlikely]] {
                    return;
                }
                c._flights.erase(key);
                if (refresh) {
                    c._counters->refreshing.fetch_sub(1, std::memory_order_acq_rel);
                }
            }
        };

        // The load called: a function, or a coroutine function whose task is awaited
        template<class F>
        static async::task<Loaded<F>> call(F& load) {
            if constexpr (async::detail::TaskFactory<F>) {
                co_return co_await load();
            } else {
                co_return load();
            }
        }

        template<class F>
        static async::task<Out<F>> run(Cache& c, Key key, F load) {
            if (optional<pair<T, typename Cache::time_point>> hit = c._get_made(key)) {
                if (c._refresh != Cache::duration::zero() && Cache::clock::now() - hit->second > c._refresh) {
                    refresh(c, key, load);
                }
                co_return Out<F>(std::move(hit->first));
            }
            tracked_ptr<Flight<F>> mine = make_tracked<Flight<F>>();
            for (;;) {
                auto [it, inserted] = c._flights.try_emplace(key, mine);
                if (!inserted) {
                    tracked_ptr<Flight<F>> theirs = static_pointer_cast<Flight<F>>(it->second);
                    if (!theirs) {
                        continue;
                    }
                    co_return co_await theirs->done;   // the leader's value, error or exception
                }
                break;
            }
            // the leader. Every path out of here sets the promise
            // (PromiseGuard) and takes the flight out (FlightEnd): a throw
            // anywhere after the insertion (the load, the put, a copy of the
            // value for the waiters) is what the waiters get, and the next
            // call of the key loads again, rather than awaiting this flight
            // for good; an abandoned load the same, from the sweep
            FlightEnd end{c, key, false};
            async::detail::PromiseGuard<Out<F>> guard(mine->done);
            optional<Out<F>> out;
            try {
                if (optional<T> v = c.get(key)) {   // the cache once more: a flight ended between the miss and the insertion
                    out.emplace(std::move(*v));
                } else {
                    optional<Loaded<F>> got;
                    got.emplace(co_await call(load));
                    if constexpr (cache_load_expected<Loaded<F>>) {
                        if (got->has_value()) {
                            c.put(key, **got);
                        }
                    } else {
                        c.put(key, *got);
                    }
                    out.emplace(std::move(*got));
                }
                guard.set_value(*out);   // after the put: a caller after the flight finds the entry
            } catch (...) {
                guard.fail(std::current_exception());
                throw;
            }
            co_return std::move(*out);
        }

        // A load in the background, unless one is in flight for the key:
        // its value replaces the entry, its failure leaves the old one
        template<class F>
        static void refresh(Cache& c, const Key& key, F& load) {
            tracked_ptr<Flight<F>> mine = make_tracked<Flight<F>>();
            if (!c._flights.try_emplace(key, mine).second) {
                return;
            }
            c._counters->refreshing.fetch_add(1, std::memory_order_acq_rel);
            async::go(background(c, key, load, std::move(mine)));
        }

        // The flight and the count of the refresh ended on every path
        // (FlightEnd), the promise set on every path (PromiseGuard, whose
        // wakes are quiet: a wake that cannot start the workers would throw
        // and leave the waiters after it unwoken)
        template<class F>
        static async::task<> background(Cache& c, Key key, F load, tracked_ptr<Flight<F>> mine) {
            FlightEnd end{c, key, true};
            async::detail::PromiseGuard<Out<F>> guard(mine->done);
            try {
                Loaded<F> got = co_await call(load);
                if constexpr (cache_load_expected<Loaded<F>>) {
                    if (got.has_value()) {
                        c.put(key, *got);
                    }
                } else {
                    c.put(key, got);
                }
                guard.set_value(Out<F>(std::move(got)));
            } catch (...) {
                (void)guard.fail(std::current_exception());   // unless set already: the copy for the waiters threw after the set
            }
        }
    };
}
