//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Cost of a weak pointer: SGCL's weak_ptr (a tracked_ptr to a cell the
// collector expires) against std::weak_ptr (a second reference count).
//   weak_ptr <sgcl|shared> [threads=1] [op=lock|copy|make|expired|churn|make_old|lock_old|
//     collect_live|collect_dying|collect_dying4|collect_small|lock_one|lock_line|
//     collect_locked|collect_locked4|find|find_large] [interval=100]
//   lock: a weak pointer to a live object locked, the strong pointer dropped
//   expired: a weak pointer to a dead object locked: the null answer
//   copy: a weak pointer copied into a local
//   make: a weak pointer made from a strong pointer (SGCL: a cell allocated;
//     the object's state is the cycle's after the first, nothing stored)
//   churn: a new object and a weak pointer to it, each replacing the last
//     (SGCL: the new object's state is the cycle's already, nothing stored)
//   make_old: a weak pointer made to each of 262 144 objects made before
//     two full collections and not touched since (SGCL: the shade stores the
//     object's state, weak_ptr.h: _make_cell); new objects and collections
//     between the rounds, outside the time
//   lock_old: the first lock after a flip: rounds of 262 144 objects with a
//     weak pointer each, two full collections, then each locked once (SGCL:
//     the barrier's slow path, the state raised by a store); the rounds'
//     locks timed
//   collect_live, collect_dying, collect_dying4, collect_small: one forced
//     full collection (threads=1; the mean of 8) with 10^6 weak pointers to
//     10^6 live objects, to 10^6 objects that die in it, four each to
//     250 000 that die, and 1000 to live objects (SGCL: the weak phase, a
//     dying cell blocked by the walk and expired by the settling, two
//     stores on its word, DESIGN 1382); ns/op is per collection
//   lock_one, lock_line: every thread locks one object (lock_one) or an
//     object of its own made one after another, their states on one line
//     (lock_line), while another thread runs full collections back to back,
//     so that locks keep meeting a flip and the weak phase; ns/op per lock,
//     cycles= the collections completed meanwhile
//   collect_locked, collect_locked4: one forced full collection (the mean
//     of 8 after a warm-up) while `threads` threads lock, in a loop, random
//     ones of 80 000 (collect_locked) or 320 000 (collect_locked4) objects
//     that only weak pointers hold, `interval` empty loop steps after each
//     lock (100 by default; the fourth argument: the review of DESIGN 1194,
//     R2-1, measured 100 to 50 000) (SGCL: every lock of an object the
//     marking has not reached raises its state, which the marking then
//     follows; a lock whose hazard the pass after the weak phase's walk
//     finds hands its object to the marking, one that reads the block
//     returns null, DESIGN 1382); the locks start 2 ms before
//     the collection and pause after it, while the objects that died in it
//     are replaced; ns/op per collection, died= the objects a collection
//     found unreachable, the mean
//   find, find_large: a lookup of a weak_map<Node, long> of 1000 (find) or
//     100 000 (find_large) live keys, each key in turn (threads=1; SGCL: the
//     cell's word read without a lock, a cycle's block seen through;
//     Go: a map keyed by weak.Pointer, the key made by weak.Make)
// Prints nanoseconds per operation (make_old, lock_old: the slowest
// thread's summed rounds).
#include <benchmarks/common.h>
#include <benchmarks/placement.h>   // SGCL_BENCH_PAD_PAGES: the objects moved on purpose (lock_line's states line), for A/B runs
#include <sgcl/core.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <chrono>
#include <cstring>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>
namespace {
    struct Node {   // a line of its own: the threads' control blocks must not share one
        long v;
        char pad[120];
    };
    const long iters = 20'000'000;
    const long old_batch = 1 << 18;   // make_old: objects a round

    bool is_op(const char* op) {
        for (const char* known : {"lock", "copy", "make", "expired", "churn", "make_old", "lock_old", "collect_live", "collect_dying", "collect_dying4", "collect_small", "lock_one", "lock_line", "collect_locked", "collect_locked4", "find", "find_large"}) {
            if (!std::strcmp(op, known)) {
                return true;
            }
        }
        return false;
    }

    // make_old on one thread: rounds of old_batch objects made, collected
    // twice (SGCL: their states left as the sweep's retire leaves a
    // survivor's), then a weak pointer made to each, the rounds' time
    // summed into `ns`
    template<class Strong, class Weak, class Vec, class Make>
    long make_old(Make& make, double& ns) {
        long sum = 0;
        long done = 0;
        double seconds = 0;
        Vec objects;
        for (; done + old_batch <= iters; done += old_batch) {
            objects.clear();
            for (long i = 0; i < old_batch; ++i) {
                objects.push_back(make());
            }
            if constexpr (!std::is_same_v<Strong, std::shared_ptr<Node>>) {
                sgcl::collector::force_collect(true);
                sgcl::collector::force_collect(true);
            }
            auto t0 = bench::Clock::now();
            for (long i = 0; i < old_batch; ++i) {
                Weak made = objects[i];
                sum += made.expired();
            }
            seconds += bench::seconds_since(t0);
        }
        ns = seconds * 1e9 / double(done);
        return sum;
    }

    // lock_old on one thread: rounds of old_batch objects with a weak
    // pointer each, collected twice (their states those of a survivor),
    // then each weak pointer locked once, the rounds' time summed into `ns`
    template<class Strong, class Weak, class Vec, class Make>
    long lock_old(Make& make, double& ns) {
        long sum = 0;
        long done = 0;
        double seconds = 0;
        Vec objects;
        // the weak pointers where a tracked word may live: an sgcl::vector
        std::conditional_t<std::is_same_v<Strong, std::shared_ptr<Node>>, std::vector<Weak>, sgcl::vector<Weak>> weak_list;
        for (; done + old_batch <= iters; done += old_batch) {
            objects.clear();
            weak_list.clear();
            for (long i = 0; i < old_batch; ++i) {
                objects.push_back(make());
            }
            for (long i = 0; i < old_batch; ++i) {
                weak_list.push_back(Weak(objects[i]));
            }
            if constexpr (!std::is_same_v<Strong, std::shared_ptr<Node>>) {
                sgcl::collector::force_collect(true);
                sgcl::collector::force_collect(true);
            }
            auto t0 = bench::Clock::now();
            for (long i = 0; i < old_batch; ++i) {
                if (auto p = weak_list[i].lock()) {
                    sum += p->v;
                }
            }
            seconds += bench::seconds_since(t0);
        }
        ns = seconds * 1e9 / double(done);
        return sum;
    }

    // A weak pointer whose object is dropped: made on a thread of its
    // own, which exits, so that no stale word of any live stack keeps the
    // object (README, "Stack roots"); the weak pointer comes back through
    // a local of this frame, assigned from the other thread
    template<class Strong, class Weak, class Make>
    Weak make_dropped(Make& make) {
        if constexpr (std::is_same_v<Strong, std::shared_ptr<Node>>) {
            return Weak(make());   // the count drops to zero here
        } else {
            sgcl::weak_ptr<Node> out;
            std::thread([&] {
                Strong strong = make();
                out = sgcl::weak_ptr<Node>(strong);
            }).join();
            return Weak(out);
        }
    }

    template<class Strong, class Weak, class Vec, class Make>
    double run(int threads, const char* op, Make make) {
        std::vector<std::thread> ws;
        std::vector<double> old_ns(threads, 0.0);
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                Strong strong;
                Weak weak;
                if (!std::strcmp(op, "make_old")) {
                    long sum = make_old<Strong, Weak, Vec>(make, old_ns[t]);
                    asm volatile("" : : "r"(sum) : "memory");
                    return;
                }
                if (!std::strcmp(op, "lock_old")) {
                    long sum = lock_old<Strong, Weak, Vec>(make, old_ns[t]);
                    asm volatile("" : : "r"(sum) : "memory");
                    return;
                }
                if (!std::strcmp(op, "expired")) {
                    // the object dropped and collected (or its count gone): the
                    // weak pointer answers null from then on
                    // a stale word of some frame may keep one object through
                    // the cycles (README, "Stack roots"): another is made then
                    for (int attempt = 0; attempt < 8; ++attempt) {
                        weak = make_dropped<Strong, Weak>(make);
                        if constexpr (std::is_same_v<Strong, std::shared_ptr<Node>>) {
                            break;
                        } else {
                            sgcl::collector::clear_stack();
                            for (int i = 0; i < 3; ++i) {
                                sgcl::collector::force_collect(true);
                            }
                            if (weak.expired()) {
                                break;
                            }
                        }
                    }
                    if (!weak.expired()) {
                        std::fprintf(stderr, "no object expired: the numbers below are of a live one\n");
                    }
                } else {
                    strong = make();
                    weak = strong;
                }
                long sum = 0;
                if (!std::strcmp(op, "lock") || !std::strcmp(op, "expired")) {
                    for (long i = 0; i < iters; ++i) {
                        if (auto p = weak.lock()) {
                            sum += p->v;
                        }
                    }
                } else if (!std::strcmp(op, "copy")) {
                    for (long i = 0; i < iters; ++i) {
                        Weak copy = weak;
                        sum += copy.expired();
                    }
                } else if (!std::strcmp(op, "churn")) {
                    for (long i = 0; i < iters; ++i) {
                        strong = make();
                        weak = strong;
                        sum += weak.expired();
                    }
                } else {
                    for (long i = 0; i < iters; ++i) {
                        Weak made = strong;
                        sum += made.expired();
                    }
                }
                asm volatile("" : : "r"(sum) : "memory");
            });
        }
        for (auto& w : ws) {
            w.join();
        }
        if (!std::strcmp(op, "make_old") || !std::strcmp(op, "lock_old")) {
            return *std::max_element(old_ns.begin(), old_ns.end());
        }
        return bench::seconds_since(t0) * 1e9 / iters;
    }
}
namespace {
    // collect_*: one forced full collection with weak pointers held, the
    // mean of 8 (a warm-up collection first); SGCL only (a reference count
    // has no collection)
    struct Cells {
        sgcl::vector<sgcl::tracked_ptr<Node>> live;
        sgcl::vector<sgcl::weak_ptr<Node>> weak;
    };

    SGCL_NOINLINE void fill_cells(Cells& c, long objects, int per_object, bool keep) {
        c.live.clear();
        c.weak.clear();
        for (long i = 0; i < objects; ++i) {
            auto n = sgcl::tracked_ptr<Node>(sgcl::make_tracked<Node>());
            for (int k = 0; k < per_object; ++k) {
                c.weak.push_back(sgcl::weak_ptr<Node>(n));
            }
            if (keep) {
                c.live.push_back(n);
            }
        }
    }

    double collect_case(const char* op) {
        long objects = 1'000'000;
        int per_object = 1;
        bool keep = true;
        if (!std::strcmp(op, "collect_dying")) {
            keep = false;
        } else if (!std::strcmp(op, "collect_dying4")) {
            objects = 250'000;
            per_object = 4;
            keep = false;
        } else if (!std::strcmp(op, "collect_small")) {
            objects = 1000;
        }
        auto c = sgcl::tracked_ptr<Cells>(sgcl::make_tracked<Cells>());
        double seconds = 0;
        size_t expired = 0;
        for (int round = 0; round < 9; ++round) {
            fill_cells(*c, objects, per_object, keep);
            sgcl::collector::clear_stack();
            auto t0 = bench::Clock::now();
            sgcl::collector::force_collect(true);   // the measured one: the targets die in it (dying), or live
            if (round > 0) {
                seconds += bench::seconds_since(t0);
            }
            expired = 0;
            for (auto& w : c->weak) {
                expired += w.expired();
            }
        }
        if (keep ? expired != 0 : expired != c->weak.size()) {
            std::fprintf(stderr, "%s: %zu of %zu weak pointers expired, not what the case claims\n", op, expired, c->weak.size());
        }
        return seconds * 1e9 / 8;
    }

    // lock_one, lock_line: the threads lock while one more thread runs full
    // collections back to back
    double contended_case(int threads, const char* op, size_t& cycles) {
        const long n = iters;
        bool one = !std::strcmp(op, "lock_one");
        auto objects = sgcl::tracked_ptr<sgcl::vector<sgcl::tracked_ptr<Node>>>(sgcl::make_tracked<sgcl::vector<sgcl::tracked_ptr<Node>>>());
        auto weak = sgcl::tracked_ptr<sgcl::vector<sgcl::weak_ptr<Node>>>(sgcl::make_tracked<sgcl::vector<sgcl::weak_ptr<Node>>>());
        for (int t = 0; t < (one ? 1 : threads); ++t) {
            objects->push_back(sgcl::make_tracked<Node>());   // one after another: neighbouring slots, one line of states
            weak->push_back(sgcl::weak_ptr<Node>(objects->back()));
        }
        std::atomic<bool> stop{false};
        std::atomic<size_t> done{0};
        std::atomic<size_t> collections{0};
        std::thread collector([&] {
            while (!stop.load(std::memory_order_relaxed)) {
                sgcl::collector::force_collect(true);
                collections.fetch_add(1, std::memory_order_relaxed);
            }
        });
        auto* w = weak.get();   // the frame's tracked_ptr keeps the vector
        std::vector<std::thread> ws;
        auto t0 = bench::Clock::now();
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, w, t] {
                auto& mine = (*w)[one ? 0 : t];
                long sum = 0;
                for (long i = 0; i < n; ++i) {
                    if (auto p = mine.lock()) {
                        sum += p->v;
                    }
                }
                asm volatile("" : : "r"(sum) : "memory");
                done.fetch_add(1);
            });
        }
        for (auto& t : ws) {
            t.join();
        }
        double ns = bench::seconds_since(t0) * 1e9 / double(n);
        stop = true;
        collector.join();
        cycles = collections.load();
        return ns;
    }
}

namespace {
    // collect_locked, collect_locked4: the objects held by the weak pointers
    // of a board alone; the lockers pause (run down, every locker out of
    // its stretch: the seq_cst pair of `active` and `run`) while the board
    // is refilled
    struct LockBoard {
        sgcl::vector<sgcl::weak_ptr<Node>> weak;
    };

    // The cells whose object died made again; the number replaced
    SGCL_NOINLINE long refill(LockBoard& b, long objects) {
        long made = 0;
        if (long(b.weak.size()) != objects) {
            b.weak.resize(objects);
        }
        for (auto& w : b.weak) {
            if (w.expired()) {
                auto n = sgcl::tracked_ptr<Node>(sgcl::make_tracked<Node>());
                n->v = 1;
                w = n;
                ++made;
            }
        }
        return made;
    }

    double locked_case(int threads, const char* op, int work, double& died) {
        const long objects = !std::strcmp(op, "collect_locked4") ? 320'000 : 80'000;
        // work: loop steps between two locks (100: a lock every 30 to 60 ns a thread)
        auto board = sgcl::tracked_ptr<LockBoard>(sgcl::make_tracked<LockBoard>());
        refill(*board, objects);
        sgcl::collector::clear_stack();
        auto* b = board.get();   // the frame's tracked_ptr keeps the board
        std::atomic<bool> run{false};
        std::atomic<bool> stop{false};
        std::atomic<int> active{0};
        std::vector<std::thread> lockers;
        for (int t = 0; t < threads; ++t) {
            lockers.emplace_back([&, b, t] {
                uint64_t x = 0x9e3779b97f4a7c15ull * uint64_t(t + 1);
                long sum = 0;
                while (!stop.load(std::memory_order_relaxed)) {
                    active.fetch_add(1, std::memory_order_seq_cst);
                    if (!run.load(std::memory_order_seq_cst)) {
                        active.fetch_sub(1, std::memory_order_release);
                        std::this_thread::yield();
                        continue;
                    }
                    while (run.load(std::memory_order_relaxed)) {
                        for (int k = 0; k < 64; ++k) {
                            x ^= x << 13;
                            x ^= x >> 7;
                            x ^= x << 17;
                            if (auto p = b->weak[long(x % uint64_t(objects))].lock()) {
                                sum += p->v;
                            }
                            for (int w = 0; w < work; ++w) {   // the program's work with what it locked
                                asm volatile("" : : : "memory");
                            }
                        }
                    }
                    active.fetch_sub(1, std::memory_order_release);
                }
                asm volatile("" : : "r"(sum) : "memory");
            });
        }
        double seconds = 0;
        long died_sum = 0;
        for (int round = 0; round < 9; ++round) {
            run.store(true, std::memory_order_seq_cst);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            auto t0 = bench::Clock::now();
            sgcl::collector::force_collect(true);
            double s = bench::seconds_since(t0);
            run.store(false, std::memory_order_seq_cst);
            while (active.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
            long made = refill(*b, objects);
            if (round > 0) {
                seconds += s;
                died_sum += made;
            }
        }
        stop = true;
        for (auto& t : lockers) {
            t.join();
        }
        died = double(died_sum) / 8;
        return seconds * 1e9 / 8;
    }
}

namespace {
    // find, find_large: the keys held by the frame's vector, looked up in turn
    double find_case(const char* op) {
        const long keys = !std::strcmp(op, "find_large") ? 100'000 : 1000;
        auto objects = sgcl::tracked_ptr<sgcl::vector<sgcl::tracked_ptr<Node>>>(sgcl::make_tracked<sgcl::vector<sgcl::tracked_ptr<Node>>>());
        auto map = sgcl::tracked_ptr<sgcl::weak_map<Node, long>>(sgcl::make_tracked<sgcl::weak_map<Node, long>>());
        for (long i = 0; i < keys; ++i) {
            objects->push_back(sgcl::make_tracked<Node>());
            map->insert(objects->back(), i);
        }
        sgcl::collector::force_collect(true);
        long sum = 0;
        auto& m = *map;
        auto& o = *objects;
        for (long i = 0; i < keys; ++i) {   // warm-up
            sum += m.find(o[i]) != m.end();
        }
        long missed = keys - sum;
        auto t0 = bench::Clock::now();
        for (long i = 0, k = 0; i < iters; ++i) {
            auto it = m.find(o[k]);
            if (it != m.end()) {
                sum += it->value;
            } else {
                ++missed;
            }
            k = k + 1 == keys ? 0 : k + 1;
        }
        double ns = bench::seconds_since(t0) * 1e9 / double(iters);
        asm volatile("" : : "r"(sum) : "memory");
        if (missed) {
            std::fprintf(stderr, "%s: %ld lookups missed a live key\n", op, missed);
        }
        return ns;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    int threads = argc > 2 ? std::atoi(argv[2]) : 1;
    const char* op = argc > 3 ? argv[3] : "lock";
    int interval = argc > 4 ? std::atoi(argv[4]) : 100;
    if (!bench::has_variant(variant, {"sgcl", "shared"}) || threads < 1 || !is_op(op) || interval < 0) {
        std::fprintf(stderr, "usage: weak_ptr <sgcl|shared> [threads] [lock|copy|make|expired|churn|make_old|lock_old|collect_live|collect_dying|collect_dying4|collect_small|lock_one|lock_line|collect_locked|collect_locked4|find|find_large] [interval]\n");
        return 2;
    }
    if (!std::strncmp(op, "find", 4)) {
        if (std::strcmp(variant, "sgcl")) {
            std::fprintf(stderr, "weak_ptr: %s is a case of sgcl's weak_map, sgcl only\n", op);
            return 2;
        }
        double ns = find_case(op);
        std::printf("%s threads=1 op=%s ns/op=%.2f\n", variant, op, ns);
        return 0;
    }
    bool collect = !std::strncmp(op, "collect_", 8);
    bool locked = !std::strncmp(op, "collect_locked", 14);
    collect = collect && !locked;
    bool contended = !std::strcmp(op, "lock_one") || !std::strcmp(op, "lock_line");
    if ((collect || contended || locked) && std::strcmp(variant, "sgcl")) {
        std::fprintf(stderr, "weak_ptr: %s is a case of the collector's, sgcl only\n", op);
        return 2;
    }
    if (collect) {
        double ns = collect_case(op);
        std::printf("%s threads=1 op=%s ns/op=%.2f\n", variant, op, ns);
        return 0;
    }
    if (locked) {
        double died = 0;
        double ns = locked_case(threads, op, interval, died);
        std::printf("%s threads=%d op=%s interval=%d ns/op=%.2f died=%.0f\n", variant, threads, op, interval, ns, died);
        return 0;
    }
    if (contended) {
        size_t cycles = 0;
        double ns = contended_case(threads, op, cycles);
        std::printf("%s threads=%d op=%s ns/op=%.2f cycles=%zu\n", variant, threads, op, ns, cycles);
        return 0;
    }
    double ns = !std::strcmp(variant, "sgcl")
        ? run<sgcl::tracked_ptr<Node>, sgcl::weak_ptr<Node>, sgcl::vector<sgcl::tracked_ptr<Node>>>(threads, op, [] { return sgcl::make_tracked<Node>(); })
        : run<std::shared_ptr<Node>, std::weak_ptr<Node>, std::vector<std::shared_ptr<Node>>>(threads, op, [] { return std::make_shared<Node>(); });
    std::printf("%s threads=%d op=%s ns/op=%.2f\n", variant, threads, op, ns);
    return 0;
}
