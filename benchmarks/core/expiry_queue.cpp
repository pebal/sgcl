//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The cost of an expiry_queue and of weak pointers as keys (DESIGN 1380,
// 1381, 1410): what a program pays to learn which of its objects are gone
// and to erase what it kept for them.
//   expiry_queue <op> [n=1000000] [rounds=5]
//   watch: n live objects, each watched once; the calls alone, the best
//     round
//   idle_drain: a drain of a queue watching n live objects that finds
//     nothing, per watched object (rounds * 20 drains)
//   expire: n watched objects dropped; full collections (at most three) and
//     drains until every object was handed out, per object; freed_ns/op= one
//     more collection waited for, so that the objects' memory is free on
//     either side
//   map_erase: n keys of a weak_map, each object watched; the keys dropped,
//     one collection, the drain erasing each entry by the key it gets, per
//     entry; collect_after_ns/op= one more collection
//   take: n watched objects dropped, one collection, then the drain alone
//     that hands every one out (the reader's work), per object
//   walk: a full collection while a queue watches n live objects, per
//     object; collect_live, its control: the same objects, no queue
//   collect_weak: the control of the weak phase without a queue: n objects
//     each with a weak pointer, dropped, one full collection, per object
//   threads: more threads than cores (the hardware threads and 8) make n
//     objects in all, each watched by one shared queue and dropped at once,
//     while one thread reads the queue and one runs full collections back
//     to back; from the start until every object was handed out, per
//     object (the form of entries watches and drains under a mutex, which
//     its page asks of a program sharing it)
//   map_sweep: n keys of a weak_map, every second one dropped, one
//     collection; sweep() alone, per entry
//   key_tracked: a map keyed by tracked_ptr of n live objects, each key
//     looked up in turn, 20 M lookups
//   key_weak: the same map keyed by weak pointers, each key's own weak
//     pointer looked up; key_weak_other: looked up by a weak pointer made
//     again from the object, a cell of its own
// Go: benchmarks/go/expiry_queue (runtime.AddCleanup and weak.Pointer keys).
// The queue's two forms compile here: the list of the expired (DESIGN 1410:
// watch(object), drain(f)) and, for an A/B's side A of a tip before it, the
// queue of entries with a function each (watch(object, f), drain()).
// key_weak and key_weak_other need the weak pointers' equality and hash
// (DESIGN 1381): a build without them answers status 2 for them. Prints one
// line: sgcl op=<op> n=<n> ns/op=<figure> and the case's named fields.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/weak_map.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace {
    struct Node {
        long value = 0;
        long pad = 0;
    };

    using Objects = sgcl::vector<sgcl::tracked_ptr<Node>>;

    // Whether this build's weak pointers compare and hash: asked of a
    // template parameter, so that a build without them compiles the rest
    template<class N>
    concept WeakKeys = requires(const sgcl::weak_ptr<N>& w) {
        std::hash<sgcl::weak_ptr<N>>{}(w);
        w == w;
    };

    // The queue of entries with a function each (the form before DESIGN 1410)
    template<class Q>
    concept EntryQueue = requires(Q& q, const sgcl::tracked_ptr<Node>& p) {
        q.watch(p, [](const auto&) {});
        q.drain();
    };

    // One object watched: f is the entry's function in the form of
    // entries, given to drain() in the list's form
    template<class Q, class F>
    SGCL_INLINE_HOT void watch_one(Q& q, const sgcl::tracked_ptr<Node>& p, F& f) {
        if constexpr (EntryQueue<Q>) {
            (void)q.watch(p, f);
        } else {
            q.watch(p);
        }
    }

    template<class Q, class F>
    size_t drain_all(Q& q, F& f) {
        if constexpr (EntryQueue<Q>) {
            return q.drain();
        } else {
            return q.drain(f);
        }
    }

    SGCL_NOINLINE void fill(Objects& objects, long n) {
        objects.clear();
        for (long i = 0; i < n; ++i) {
            objects.push_back(sgcl::make_tracked<Node>());
        }
    }

    struct Result {
        double ns = 0;
        double after_ns = 0;   // expire: freed; map_erase: the collection after
        long count = 0;        // expire: handed out; map_erase: entries erased; map_sweep: entries dropped
        long other = 0;        // expire: collections; map_erase, map_sweep: entries left
    };

    using Queue = sgcl::expiry_queue<Node>;

    SGCL_NOINLINE double watch_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        long calls = 0;
        auto f = [&calls](const auto&) { ++calls; };
        double best = 1e300;
        for (long r = 0; r <= rounds; ++r) {   // round 0 warms up
            Queue q;
            auto& o = *objects;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                watch_one(q, o[i], f);
            }
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (r > 0 && ns < best) {
                best = ns;
            }
            q.clear();
        }
        if (calls) {
            std::fprintf(stderr, "watch: %ld called for live objects\n", calls);
        }
        return best;
    }

    SGCL_NOINLINE double idle_drain_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        long calls = 0;
        auto f = [&calls](const auto&) { ++calls; };
        Queue q;
        for (long i = 0; i < n; ++i) {
            watch_one(q, (*objects)[i], f);
        }
        drain_all(q, f);   // warms up
        auto t0 = bench::Clock::now();
        for (long r = 0; r < rounds; ++r) {
            drain_all(q, f);
        }
        double ns = bench::seconds_since(t0) * 1e9 / double(n) / double(rounds);
        q.clear();
        if (calls) {
            std::fprintf(stderr, "idle_drain: %ld called for live objects\n", calls);
        }
        return ns;
    }

    // The objects made, watched and dropped in a frame of their own, which
    // the caller's clear_stack then zeroes
    template<class F>
    SGCL_NOINLINE void expire_round(Queue& q, Objects& objects, long n, F& f) {
        fill(objects, n);
        for (long i = 0; i < n; ++i) {
            watch_one(q, objects[i], f);
        }
        objects.clear();
    }

    SGCL_NOINLINE Result expire_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        Result best;
        best.ns = 1e300;
        for (long r = 0; r <= rounds; ++r) {
            Queue q;
            long calls = 0;
            auto f = [&calls](const auto&) { ++calls; };
            expire_round(q, *objects, n, f);
            sgcl::collector::clear_stack();
            long collections = 0;
            auto t0 = bench::Clock::now();
            while (calls < n && collections < 3) {
                sgcl::collector::force_collect(true);
                ++collections;
                drain_all(q, f);
            }
            double called = bench::seconds_since(t0) * 1e9 / double(n);
            sgcl::collector::force_collect(true);
            double freed = bench::seconds_since(t0) * 1e9 / double(n);
            if (r > 0 && called < best.ns) {
                best = {called, freed, calls, collections};
            }
            q.clear();
        }
        return best;
    }

    SGCL_NOINLINE Result take_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        Result best;
        best.ns = 1e300;
        for (long r = 0; r <= rounds; ++r) {
            Queue q;
            long calls = 0;
            auto f = [&calls](const auto&) { ++calls; };
            expire_round(q, *objects, n, f);
            sgcl::collector::clear_stack();
            sgcl::collector::force_collect(true);
            auto t0 = bench::Clock::now();
            drain_all(q, f);
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (r > 0 && ns < best.ns) {
                best = {ns, 0, calls, 1};
            }
            q.clear();
        }
        return best;
    }

    using WeakMap = sgcl::weak_map<Node, long>;

    template<class F>
    SGCL_NOINLINE void map_round(Queue& q, const sgcl::tracked_ptr<WeakMap>& map, Objects& objects, long n, F& f) {
        fill(objects, n);
        for (long i = 0; i < n; ++i) {
            map->insert(objects[i], i);
            watch_one(q, objects[i], f);
        }
        objects.clear();
    }

    SGCL_NOINLINE Result map_erase_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        Result best;
        best.ns = 1e300;
        for (long r = 0; r <= rounds; ++r) {
            auto map = sgcl::tracked_ptr<WeakMap>(sgcl::make_tracked<WeakMap>());
            Queue q;
            long erased = 0;
            auto f = [&map, &erased](const auto& key) { erased += long(map->erase(key)); };
            map_round(q, map, *objects, n, f);
            sgcl::collector::clear_stack();
            sgcl::collector::force_collect(true);
            auto t0 = bench::Clock::now();
            drain_all(q, f);
            double drained = bench::seconds_since(t0) * 1e9 / double(n);
            auto t1 = bench::Clock::now();
            sgcl::collector::force_collect(true);
            double after = bench::seconds_since(t1) * 1e9 / double(n);
            if (r > 0 && drained < best.ns) {
                best = {drained, after, erased, long(map->size())};
            }
            q.clear();
        }
        return best;
    }

    // A full collection with n live objects watched (watched) or not: the
    // best round, per object
    SGCL_NOINLINE double walk_case(long n, long rounds, bool watched) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        long calls = 0;
        auto f = [&calls](const auto&) { ++calls; };
        Queue q;
        if (watched) {
            for (long i = 0; i < n; ++i) {
                watch_one(q, (*objects)[i], f);
            }
        }
        sgcl::collector::force_collect(true);   // warms up
        double best = 1e300;
        for (long r = 0; r < rounds; ++r) {
            auto t0 = bench::Clock::now();
            sgcl::collector::force_collect(true);
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (ns < best) {
                best = ns;
            }
        }
        drain_all(q, f);
        if (calls) {
            std::fprintf(stderr, "walk: %ld handed out for live objects\n", calls);
        }
        q.clear();
        return best;
    }

    // A worker of the threads case: its share made, watched and dropped
    template<class F>
    SGCL_NOINLINE void threads_worker(Queue& q, std::mutex& m, long count, F& f) {
        for (long i = 0; i < count; ++i) {
            auto p = sgcl::tracked_ptr<Node>(sgcl::make_tracked<Node>());
            if constexpr (EntryQueue<Queue>) {
                std::lock_guard<std::mutex> g(m);
                watch_one(q, p, f);
            } else {
                watch_one(q, p, f);
            }
        }
    }

    SGCL_NOINLINE double threads_case(long n, long rounds, long& threads_used, long& handed_out) {
        const long threads = long(std::max(2u, std::thread::hardware_concurrency())) + 8;
        threads_used = threads;
        double best = 1e300;
        for (long r = 0; r <= rounds; ++r) {
            auto queue = sgcl::tracked_ptr<sgcl::vector<Queue>>(sgcl::make_tracked<sgcl::vector<Queue>>(1));
            Queue& q = (*queue)[0];
            std::mutex m;
            std::atomic<long> handed{0};
            std::atomic<bool> done{false};
            auto f = [&handed](const auto&) { handed.fetch_add(1, std::memory_order_relaxed); };
            auto t0 = bench::Clock::now();
            std::vector<std::thread> ws;
            for (long t = 0; t < threads; ++t) {
                long count = n / threads + (t < n % threads ? 1 : 0);
                ws.emplace_back([&q, &m, count, &f] { threads_worker(q, m, count, f); });
            }
            std::thread reader([&] {
                auto deadline = bench::Clock::now() + std::chrono::seconds(60);
                while (handed.load(std::memory_order_relaxed) < n && bench::Clock::now() < deadline) {
                    if constexpr (EntryQueue<Queue>) {
                        std::lock_guard<std::mutex> g(m);
                        drain_all(q, f);
                    } else {
                        drain_all(q, f);
                    }
                    std::this_thread::yield();
                }
                done.store(true);
            });
            std::thread cycles([&] {
                while (!done.load()) {
                    sgcl::collector::force_collect(true);
                }
            });
            for (auto& w : ws) {
                w.join();
            }
            reader.join();
            cycles.join();
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (r > 0 && ns < best) {
                best = ns;
                handed_out = handed.load();
            } else if (r == 0) {
                handed_out = handed.load();
            }
            q.clear();
            if (handed.load() != n) {
                handed_out = handed.load();
                break;
            }
        }
        return best;
    }

    using Weaks = sgcl::vector<sgcl::weak_ptr<Node>>;

    SGCL_NOINLINE void weak_round(Weaks& weaks, Objects& objects, long n) {
        fill(objects, n);
        weaks.clear();
        for (long i = 0; i < n; ++i) {
            weaks.push_back(sgcl::weak_ptr<Node>(objects[i]));
        }
        objects.clear();
    }

    // The weak phase without a queue: n objects with a weak pointer each,
    // dropped, one full collection, per object; `left` counts the weak
    // pointers not expired after it
    SGCL_NOINLINE double collect_weak_case(long n, long rounds, long& left) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        auto weaks = sgcl::tracked_ptr<Weaks>(sgcl::make_tracked<Weaks>());
        double best = 1e300;
        for (long r = 0; r <= rounds; ++r) {
            weak_round(*weaks, *objects, n);
            sgcl::collector::clear_stack();
            auto t0 = bench::Clock::now();
            sgcl::collector::force_collect(true);
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (r > 0 && ns < best) {
                best = ns;
                left = 0;
                for (auto& w : *weaks) {
                    left += !w.expired();
                }
            }
        }
        return best;
    }

    SGCL_NOINLINE void sweep_round(const sgcl::tracked_ptr<WeakMap>& map, Objects& objects, long n) {
        fill(objects, n);
        for (long i = 0; i < n; ++i) {
            map->insert(objects[i], i);
        }
        for (long i = 0; i < n; i += 2) {
            objects[i] = nullptr;
        }
    }

    SGCL_NOINLINE Result map_sweep_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        Result best;
        best.ns = 1e300;
        for (long r = 0; r <= rounds; ++r) {
            auto map = sgcl::tracked_ptr<WeakMap>(sgcl::make_tracked<WeakMap>());
            sweep_round(map, *objects, n);
            sgcl::collector::clear_stack();
            sgcl::collector::force_collect(true);
            auto t0 = bench::Clock::now();
            long dropped = long(map->sweep());
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (r > 0 && ns < best.ns) {
                best = {ns, 0, dropped, long(map->size())};
            }
        }
        return best;
    }

    const long lookups = 20'000'000;

    // Each key in turn; `missed` counts the lookups that did not find a live
    // key, which the case's name promises never happens
    template<class Map, class Probes>
    double lookup_loop(const Map& m, const Probes& p, long n, long& missed) {
        long sum = 0;
        for (long i = 0; i < n; ++i) {   // warms up
            sum += m.find(p[i]) != m.end();
        }
        missed = n - sum;
        auto t0 = bench::Clock::now();
        for (long i = 0, k = 0; i < lookups; ++i) {
            auto it = m.find(p[k]);
            if (it != m.end()) {
                sum += it->second;
            } else {
                ++missed;
            }
            k = k + 1 == n ? 0 : k + 1;
        }
        double ns = bench::seconds_since(t0) * 1e9 / double(lookups);
        asm volatile("" : : "r"(sum) : "memory");
        return ns;
    }

    SGCL_NOINLINE double key_tracked_case(long n, long& missed) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        using Map = sgcl::map<sgcl::tracked_ptr<Node>, long>;
        auto m = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
        for (long i = 0; i < n; ++i) {
            m->try_emplace((*objects)[i], i);
        }
        return lookup_loop(*m, *objects, n, missed);
    }

    template<class N>
    SGCL_NOINLINE double key_weak_case(long n, bool other_cell, long& missed) {
        double ns = 0;
        if constexpr (WeakKeys<N>) {
            auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
            fill(*objects, n);
            using WeakKeysOf = sgcl::vector<sgcl::weak_ptr<N>>;
            auto keys = sgcl::tracked_ptr<WeakKeysOf>(sgcl::make_tracked<WeakKeysOf>());
            auto probes = sgcl::tracked_ptr<WeakKeysOf>(sgcl::make_tracked<WeakKeysOf>());
            using Map = sgcl::map<sgcl::weak_ptr<N>, long>;
            auto m = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
            for (long i = 0; i < n; ++i) {
                keys->push_back(sgcl::weak_ptr<N>((*objects)[i]));
                probes->push_back(other_cell ? sgcl::weak_ptr<N>((*objects)[i]) : keys->back());
                m->try_emplace(keys->back(), i);
            }
            ns = lookup_loop(*m, *probes, n, missed);
        }
        return ns;
    }

    bool is_op(const char* op) {
        for (const char* known : {"watch", "idle_drain", "expire", "take", "map_erase", "walk", "collect_live", "collect_weak", "threads", "map_sweep", "key_tracked", "key_weak", "key_weak_other"}) {
            if (!std::strcmp(op, known)) {
                return true;
            }
        }
        return false;
    }
}

int main(int argc, char** argv) {
    const char* op = argc > 1 ? argv[1] : "watch";
    long n = argc > 2 ? std::atol(argv[2]) : 1'000'000;
    long rounds = argc > 3 ? std::atol(argv[3]) : 5;
    if (!is_op(op) || n < 1 || rounds < 1) {
        std::fprintf(stderr, "usage: expiry_queue [watch|idle_drain|expire|take|map_erase|walk|collect_live|collect_weak|threads|map_sweep|key_tracked|key_weak|key_weak_other] [n] [rounds]\n");
        return 2;
    }
    bool weak_op = !std::strncmp(op, "key_weak", 8);
    if (weak_op && !WeakKeys<Node>) {
        std::fprintf(stderr, "expiry_queue: %s needs weak pointers that compare and hash (DESIGN 1381); this build has none\n", op);
        return 2;
    }
    sgcl::collector::force_collect(true);
    if (!std::strcmp(op, "watch")) {
        double ns = watch_case(n, rounds);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f\n", op, n, ns);
    } else if (!std::strcmp(op, "walk") || !std::strcmp(op, "collect_live")) {
        double ns = walk_case(n, rounds, !std::strcmp(op, "walk"));
        std::printf("sgcl op=%s n=%ld ns/op=%.3f\n", op, n, ns);
    } else if (!std::strcmp(op, "threads")) {
        long threads = 0, handed = 0;
        double ns = threads_case(n, rounds, threads, handed);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f threads=%ld handed=%ld\n", op, n, ns, threads, handed);
        if (handed != n) {
            std::fprintf(stderr, "threads: %ld of %ld handed out within the deadline\n", handed, n);
            return 1;
        }
    } else if (!std::strcmp(op, "collect_weak")) {
        long left = 0;
        double ns = collect_weak_case(n, rounds, left);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f left=%ld\n", op, n, ns, left);
    } else if (!std::strcmp(op, "idle_drain")) {
        double ns = idle_drain_case(n, rounds * 20);
        std::printf("sgcl op=%s n=%ld ns/op=%.3f\n", op, n, ns);
    } else if (!std::strcmp(op, "expire")) {
        Result e = expire_case(n, rounds);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f freed_ns/op=%.2f called=%ld collections=%ld\n", op, n, e.ns, e.after_ns, e.count, e.other);
        if (e.count != n) {
            std::fprintf(stderr, "expire: %ld of %ld handed out\n", e.count, n);
            return 1;
        }
    } else if (!std::strcmp(op, "take")) {
        Result e = take_case(n, rounds);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f handed=%ld\n", op, n, e.ns, e.count);
        if (e.count != n) {
            std::fprintf(stderr, "take: %ld of %ld handed out after one collection\n", e.count, n);
            return 1;
        }
    } else if (!std::strcmp(op, "map_erase")) {
        Result e = map_erase_case(n, rounds);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f collect_after_ns/op=%.2f erased=%ld left=%ld\n", op, n, e.ns, e.after_ns, e.count, e.other);
        if (e.count != n || e.other) {
            std::fprintf(stderr, "map_erase: %ld of %ld entries erased, %ld left\n", e.count, n, e.other);
            return 1;
        }
    } else if (!std::strcmp(op, "map_sweep")) {
        Result e = map_sweep_case(n, rounds);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f dropped=%ld left=%ld\n", op, n, e.ns, e.count, e.other);
    } else {
        long missed = 0;
        double ns = !std::strcmp(op, "key_tracked") ? key_tracked_case(n, missed) : key_weak_case<Node>(n, !std::strcmp(op, "key_weak_other"), missed);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f\n", op, n, ns);
        if (missed) {
            std::fprintf(stderr, "%s: %ld lookups missed a live key\n", op, missed);
            return 1;
        }
    }
    return 0;
}
