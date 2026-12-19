//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The cost of a weak_map (DESIGN 1411): its insertion, lookup and erasure,
// how long it keeps the entries of dead objects and what it holds meanwhile,
// the bytes an entry and a collection beside a large map.
//   weak_map <op> [n=1000000] [rounds=5] [helpers=0]
//   insert: n live objects inserted into a new map (operator[]), per
//     insertion, the best round
//   find: a map of n live keys, each looked up in turn, 20 M lookups
//   erase_insert: a map of n live keys, each erased and inserted again in
//     turn, 10 M pairs, per pair
//   churn: a window of n live keys, each step makes an object, inserts it
//     and lets go of the oldest; 4 M steps, the collector on its own policy;
//     per step; held= the most entries the map held (sampled every 1024
//     steps), cycles= the collections meanwhile
//   bytes: n live keys; the managed bytes in use after full collections,
//     with the map and without it, per entry (bytes/entry=)
//   cycle: a full collection beside a map of n live keys, per collection
//     (ns/op), the best of rounds; young_ns= a young cycle's; a line
//     `round` a cycle gives the collector's counters after it (its wall
//     and CPU time, the objects marked, the heap, the weak cells, the
//     expiry nodes, the phases); [helpers=0]: the helper threads of
//     every pass; 0 the collector's policy, the warm-up cycles then
//     running until the policy has switched off the helpers the fill
//     switched on, so that the rounds run on the collector's thread alone
//   cycle_none: the same with the n objects alone, no map
//   cycle_queue: the same with the map and a plain expiry_queue watching
//     the n objects
//   purge: n entries of objects let go of together, full collections; then
//     calls that change the map (an insertion of a held key) until the dead
//     entries are gone: per dead entry (ns/op), calls= how many, first_ns=
//     the first call, most_ns= the longest call
//   sweep: the same, sweep() alone, per dead entry
//   sweep_few: n live entries and n / 100 dead ones beside them, one
//     collection; sweep() alone, per dead entry
// Go: benchmarks/go/weak_map, a map keyed by weak.Pointer whose dead keys a
// runtime.AddCleanup per object hands to the map's owner, which erases at
// most 8 at each insertion (the same bound as the map's).
// Prints one line: sgcl op=<op> n=<n> ns/op=<figure> and the case's named
// fields.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/weak_map.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
    struct Node {
        long value = 0;
        long pad = 0;
    };

    using Map = sgcl::weak_map<Node, long>;
    using Objects = sgcl::vector<sgcl::tracked_ptr<Node>>;
    using Queue = sgcl::expiry_queue<Node>;

    SGCL_NOINLINE void fill(Objects& objects, long n) {
        objects.clear();
        for (long i = 0; i < n; ++i) {
            objects.push_back(sgcl::make_tracked<Node>());
        }
    }

    struct Result {
        double ns = 0;
        double other_ns = 0;
        long calls = 0;
        double most_ns = 0;
        long held = 0;
        long cycles = 0;
        double bytes = 0;
    };

    SGCL_NOINLINE Result insert_case(long n, long rounds) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        Result r;
        r.ns = 1e300;
        for (long round = 0; round <= rounds; ++round) {   // round 0 warms up
            auto map = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
            auto& m = *map;
            auto& o = *objects;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                m[o[i]] = i;
            }
            double ns = bench::seconds_since(t0) * 1e9 / double(n);
            if (round > 0) {
                r.ns = std::min(r.ns, ns);
            }
            if ((long)m.size() != n) {
                std::fprintf(stderr, "insert: %zu entries of %ld\n", m.size(), n);
                std::exit(1);
            }
        }
        return r;
    }

    SGCL_NOINLINE Result find_case(long n) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        auto map = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
        auto& m = *map;
        auto& o = *objects;
        for (long i = 0; i < n; ++i) {
            m[o[i]] = i;
        }
        sgcl::collector::force_collect(true);
        long sum = 0, missed = 0;
        for (long i = 0; i < n; ++i) {   // warm-up
            missed += m.find(o[i]) == m.end();
        }
        constexpr long Lookups = 20'000'000;
        auto t0 = bench::Clock::now();
        for (long i = 0, k = 0; i < Lookups; ++i) {
            auto it = m.find(o[k]);
            if (it != m.end()) {
                sum += it->value;
            } else {
                ++missed;
            }
            k = k + 1 == n ? 0 : k + 1;
        }
        Result r;
        r.ns = bench::seconds_since(t0) * 1e9 / double(Lookups);
        asm volatile("" : : "r"(sum) : "memory");
        if (missed) {
            std::fprintf(stderr, "find: %ld lookups missed a live key\n", missed);
            std::exit(1);
        }
        return r;
    }

    SGCL_NOINLINE Result erase_insert_case(long n) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        auto map = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
        auto& m = *map;
        auto& o = *objects;
        for (long i = 0; i < n; ++i) {
            m[o[i]] = i;
        }
        for (long i = 0; i < n; ++i) {   // warm-up: every key erased and inserted once
            m.erase(o[i]);
            m[o[i]] = i;
        }
        constexpr long Pairs = 10'000'000;
        auto t0 = bench::Clock::now();
        for (long i = 0, k = 0; i < Pairs; ++i) {
            m.erase(o[k]);
            m[o[k]] = i;
            k = k + 1 == n ? 0 : k + 1;
        }
        Result r;
        r.ns = bench::seconds_since(t0) * 1e9 / double(Pairs);
        if ((long)m.size() != n) {
            std::fprintf(stderr, "erase_insert: %zu entries of %ld\n", m.size(), n);
            std::exit(1);
        }
        return r;
    }

    SGCL_NOINLINE Result churn_case(long n) {
        constexpr long Steps = 4'000'000;
        auto window = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        window->resize((size_t)n);
        auto map = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
        auto& m = *map;
        auto& w = *window;
        for (long i = 0; i < n; ++i) {   // the window full, then the steps
            w[(size_t)i] = sgcl::make_tracked<Node>();
            m[w[(size_t)i]] = i;
        }
        Result r;
        auto cycles0 = sgcl::collector::get_statistics().cycles;
        auto t0 = bench::Clock::now();
        for (long step = 0, at = 0; step < Steps; ++step) {
            sgcl::tracked_ptr<Node> object = sgcl::make_tracked<Node>();
            m[object] = step;
            w[(size_t)at] = object;   // the oldest let go of
            at = at + 1 == n ? 0 : at + 1;
            if ((step & 1023) == 0) {
                r.held = std::max(r.held, (long)m.size());
            }
        }
        r.ns = bench::seconds_since(t0) * 1e9 / double(Steps);
        r.cycles = (long)(sgcl::collector::get_statistics().cycles - cycles0);
        return r;
    }

    SGCL_NOINLINE size_t live_bytes() {
        sgcl::collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            sgcl::collector::force_collect(true);
        }
        return sgcl::collector::get_statistics().live_bytes;
    }

    SGCL_NOINLINE void bytes_fill(sgcl::tracked_ptr<Map>& map, const Objects& o, long n) {
        map = sgcl::make_tracked<Map>();
        for (long i = 0; i < n; ++i) {
            (*map)[o[(size_t)i]] = i;
        }
    }

    SGCL_NOINLINE Result bytes_case(long n) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        sgcl::tracked_ptr<Map> map;
        size_t without = live_bytes();
        bytes_fill(map, *objects, n);
        size_t with = live_bytes();
        Result r;
        r.bytes = (double(with) - double(without)) / double(n);
        r.ns = r.bytes;
        if ((long)map->size() != n) {
            std::exit(1);
        }
        return r;
    }

    // One line of the collector's counters after a cycle the case ran:
    // its wall and CPU time, what it marked, the heap, the weak cells and
    // the expiry nodes, and its phases
    SGCL_NOINLINE void print_cycle(const char* op, long round, const char* kind, double ns) {
        auto s = sgcl::collector::get_statistics();
        std::printf("round op=%s round=%ld kind=%s ns=%.0f wall_ms=%.3f cpu_ms=%.3f live_objects=%zu live_bytes=%zu "
                    "committed_bytes=%zu weak_cells=%zu expiry_watching=%zu helpers_used=%u",
                    op, round, kind, ns, s.last_cycle_ms, s.last_cycle_cpu_ms, s.live_objects, s.live_bytes,
                    s.committed_bytes, s.weak_cells, s.expiry_watching, s.last_helpers_used);
        for (int p = 0; p < 8; ++p) {
            std::printf(" %s_ms=%.3f", sgcl::collector::phase_names[p], s.phases_ms[p]);
        }
        std::printf("\n");
    }

    // with: 0 the objects alone, 1 the map, 2 the map and a plain
    // expiry_queue watching the same objects
    SGCL_NOINLINE Result cycle_case(const char* op, long n, long rounds, int with, unsigned helpers) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        auto map = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
        auto queue = sgcl::tracked_ptr<Queue>(sgcl::make_tracked<Queue>());
        if (with > 0) {
            for (long i = 0; i < n; ++i) {
                (*map)[(*objects)[(size_t)i]] = i;
            }
        }
        if (with > 1) {
            for (long i = 0; i < n; ++i) {
                queue->watch((*objects)[(size_t)i]);
            }
        }
        sgcl::collector::clear_stack();
        Result r;
        r.ns = 1e300;
        r.other_ns = 1e300;
        sgcl::collector::stepper st;
        st.helpers(helpers);
        st.full(true);
        // warm-up; under the policy until its helpers are off, which the
        // fill switched on (growth): the rounds then run on one thread
        for (int warm = 0; warm < 16; ++warm) {
            st.finish_cycle();
            print_cycle(op, -1, "full", 0);
            auto s = sgcl::collector::get_statistics();
            if (helpers != 0 || (!s.helpers_enabled && s.last_helpers_used == 0)) {
                break;
            }
        }
        for (long round = 0; round < rounds; ++round) {
            st.full(true);
            auto t0 = bench::Clock::now();
            st.finish_cycle();
            double ns = bench::seconds_since(t0) * 1e9;
            r.ns = std::min(r.ns, ns);
            print_cycle(op, round, "full", ns);
            st.full(false);
            t0 = bench::Clock::now();
            st.finish_cycle();
            ns = bench::seconds_since(t0) * 1e9;
            r.other_ns = std::min(r.other_ns, ns);
            print_cycle(op, round, "young", ns);
        }
        if ((long)map->size() != (with > 0 ? n : 0) || queue->pop() != nullptr) {
            std::exit(1);
        }
        return r;
    }

    // n entries whose objects the vector holds until the end: no cycle
    // meanwhile finds one dead, so the calls of the fill erase nothing
    SGCL_NOINLINE void drop_fill(Map& m, long n) {
        auto objects = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        fill(*objects, n);
        for (long i = 0; i < n; ++i) {
            m[(*objects)[(size_t)i]] = i;
        }
        objects->clear();
    }

    SGCL_NOINLINE Result purge_case(long n, bool sweep, bool few) {
        auto map = sgcl::tracked_ptr<Map>(sgcl::make_tracked<Map>());
        auto& m = *map;
        sgcl::tracked_ptr<Node> held = sgcl::make_tracked<Node>();
        m[held] = -1;
        auto live = sgcl::tracked_ptr<Objects>(sgcl::make_tracked<Objects>());
        if (few) {   // n live entries beside the n / 100 dead ones
            fill(*live, n);
            for (long i = 0; i < n; ++i) {
                m[(*live)[(size_t)i]] = i;
            }
            n /= 100;
        }
        drop_fill(m, n);
        sgcl::collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            sgcl::collector::force_collect(true);
        }
        Result r;
        const long dead = (long)m.size() - 1 - (long)live->size();
        if (dead != n) {
            std::fprintf(stderr, "purge: %ld dead entries before the calls, of %ld\n", dead, n);
        }
        auto t0 = bench::Clock::now();
        if (sweep) {
            r.calls = (long)m.sweep();
        } else {
            while (m.size() > 1 + live->size() && r.calls < 4 * n + 16) {
                auto c0 = bench::Clock::now();
                m[held] = r.calls;
                double ns = bench::seconds_since(c0) * 1e9;
                if (r.calls == 0) {
                    r.other_ns = ns;
                }
                r.most_ns = std::max(r.most_ns, ns);
                ++r.calls;
            }
        }
        r.ns = bench::seconds_since(t0) * 1e9 / double(std::max(dead, 1L));
        if (m.size() != 1 + live->size()) {
            std::fprintf(stderr, "purge: %zu entries left\n", m.size());
        }
        return r;
    }

    bool is_op(const char* op) {
        for (const char* known : {"insert", "find", "erase_insert", "churn", "bytes", "cycle", "cycle_none", "cycle_queue", "purge", "sweep", "sweep_few"}) {
            if (!std::strcmp(op, known)) {
                return true;
            }
        }
        return false;
    }
}

int main(int argc, char** argv) {
    const char* op = argc > 1 ? argv[1] : "insert";
    long n = argc > 2 ? std::atol(argv[2]) : 1'000'000;
    long rounds = argc > 3 ? std::atol(argv[3]) : 5;
    long helpers = argc > 4 ? std::atol(argv[4]) : 0;
    if (!is_op(op) || n < 1 || rounds < 1 || helpers < 0 || helpers > 64) {
        std::fprintf(stderr, "usage: weak_map [insert|find|erase_insert|churn|bytes|cycle|cycle_none|cycle_queue|purge|sweep|sweep_few] [n] [rounds] [helpers]\n");
        return 2;
    }
    bench::Deadline deadline(std::string("weak_map ") + op);
    Result r;
    if (!std::strcmp(op, "insert")) {
        r = insert_case(n, rounds);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f\n", op, n, r.ns);
    } else if (!std::strcmp(op, "find")) {
        r = find_case(n);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f\n", op, n, r.ns);
    } else if (!std::strcmp(op, "erase_insert")) {
        r = erase_insert_case(n);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f\n", op, n, r.ns);
    } else if (!std::strcmp(op, "churn")) {
        r = churn_case(n);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f held=%ld cycles=%ld\n", op, n, r.ns, r.held, r.cycles);
    } else if (!std::strcmp(op, "bytes")) {
        r = bytes_case(n);
        std::printf("sgcl op=%s n=%ld ns/op=%.2f bytes/entry=%.1f\n", op, n, r.ns, r.bytes);
    } else if (!std::strncmp(op, "cycle", 5)) {
        r = cycle_case(op, n, rounds, !std::strcmp(op, "cycle") ? 1 : !std::strcmp(op, "cycle_queue") ? 2 : 0, (unsigned)helpers);
        std::printf("sgcl op=%s n=%ld ns/op=%.0f young_ns=%.0f helpers=%ld\n", op, n, r.ns, r.other_ns, helpers);
    } else {
        r = purge_case(n, !std::strncmp(op, "sweep", 5), !std::strcmp(op, "sweep_few"));
        std::printf("sgcl op=%s n=%ld ns/op=%.2f calls=%ld first_ns=%.0f most_ns=%.0f\n", op, n, r.ns, r.calls, r.other_ns, r.most_ns);
    }
    return 0;
}
