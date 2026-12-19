//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The node containers' element lifetime (fix-object-destructors): what an
// insertion, an erase, a clear, a destruction and a churn cost on the
// mutator, and what the collector spends afterwards on the nodes let go of.
// One case per process, so that the peak resident size is that case's.
//   node_lifetime <container> <op> [n=1000000]
// container: map (map<long, Val>), set (set<long>), sorted_map
// (sorted_map<long, Val>), list (list<Val>), forward_list (forward_list<Val>);
// Val has a destructor.
// op: insert (n elements, shuffled keys), erase (all n one at a time: by
// key in another shuffled order, pop_front for the lists), erase_range
// (runs of 64 from the front), clear (the container of n built, then
// clear(): the time of clear alone), destroy (the same, the container's
// destructor; a full collection run after each million elements let
// go of), refill (the container of n cleared and filled again with the
// same keys: the time of both), churn (1000 elements kept, n times one inserted and the
// oldest erased).
// Prints ns per element of the operation (op_ns), the ns per element of
// one full collection run right after it (collect_ns: the collector's cost
// of what the operation let go of, plus a cycle's fixed cost), their sum,
// the process's CPU time and its peak RSS. clear and destroy repeat the
// build-and-drop so that each case runs about as long at every n.
#include <benchmarks/common.h>
#include <sgcl/core.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

namespace {
    thread_local long sink = 0;

    struct Val {
        long v;

        explicit Val(long x) noexcept
        : v(x) {
        }

        Val(const Val&) = default;

        ~Val() {
            sink += v;   // a destructor that does something, on whichever thread runs it
        }
    };

    double peak_rss_mb() {
#if !defined(_WIN32)
        rusage ru;
        getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
        return ru.ru_maxrss / 1048576.0;
#else
        return ru.ru_maxrss / 1024.0;
#endif
#else
        return 0;
#endif
    }

    std::vector<long> shuffled(long n, unsigned seed) {
        std::vector<long> k(n);
        std::iota(k.begin(), k.end(), 0);
        std::mt19937_64 rng(seed);
        std::shuffle(k.begin(), k.end(), rng);
        return k;
    }

    struct Times {
        double op = 0;        // seconds in the timed operation
        double collect = 0;   // seconds in the full collections after it
        long elements = 0;    // elements the operation handled
    };

    double collect() {
        auto t0 = bench::Clock::now();
        sgcl::collector::force_collect(true);
        return bench::seconds_since(t0);
    }

    template<class C>
    void add(C& c, long k) {
        if constexpr (requires { c.try_emplace(k, k); }) {
            c.try_emplace(k, k);
        } else if constexpr (requires { c.insert(k); }) {
            c.insert(k);
        } else if constexpr (requires { c.emplace_back(k); }) {
            c.emplace_back(k);
        } else {
            c.emplace_front(k);
        }
    }

    template<class C>
    void build(C& c, const std::vector<long>& keys) {
        for (long k : keys) {
            add(c, k);
        }
    }

    template<class C>
    constexpr bool is_keyed = requires(C c) { c.find(0L); };

    template<class C>
    SGCL_NOINLINE Times run(const std::string& op, long n) {
        Times t;
        auto keys = shuffled(n, 1);
        if (op == "insert") {
            std::optional<C> c;
            c.emplace();
            auto t0 = bench::Clock::now();
            build(*c, keys);
            t.op = bench::seconds_since(t0);
            t.elements = n;
            c.reset();
            t.collect = collect();
        } else if (op == "erase") {
            C c;
            build(c, keys);
            sgcl::collector::force_collect(true);
            auto order = shuffled(n, 2);
            auto t0 = bench::Clock::now();
            if constexpr (is_keyed<C>) {
                for (long k : order) {
                    c.erase(k);
                }
            } else {
                for (long i = 0; i < n; ++i) {
                    c.pop_front();
                }
            }
            t.op = bench::seconds_since(t0);
            t.elements = n;
            t.collect = collect();
        } else if (op == "erase_range") {
            C c;
            build(c, keys);
            sgcl::collector::force_collect(true);
            auto t0 = bench::Clock::now();
            if constexpr (requires { c.erase_after(c.before_begin(), c.end()); }) {
                while (!c.empty()) {
                    auto last = c.begin();
                    for (int i = 0; i < 64 && last != c.end(); ++i) {
                        ++last;
                    }
                    c.erase_after(c.before_begin(), last);
                }
            } else {
                while (!c.empty()) {
                    auto last = c.begin();
                    for (int i = 0; i < 64 && last != c.end(); ++i) {
                        ++last;
                    }
                    c.erase(c.begin(), last);
                }
            }
            t.op = bench::seconds_since(t0);
            t.elements = n;
            t.collect = collect();
        } else if (op == "clear" || op == "destroy") {
            long reps = std::max(1L, 2'000'000 / n);
            long since = 0;   // elements let go of since the last collection run here: one run per million
            for (long r = 0; r < reps; ++r) {
                std::optional<C> c;
                c.emplace();
                build(*c, keys);
                auto t0 = bench::Clock::now();
                if (op == "clear") {
                    c->clear();
                } else {
                    c.reset();
                }
                t.op += bench::seconds_since(t0);
                t.elements += n;
                c.reset();
                since += n;
                if (since >= 1'000'000 || r + 1 == reps) {
                    t.collect += collect();
                    since = 0;
                }
            }
        } else if (op == "refill") {
            long reps = std::max(1L, 2'000'000 / n);
            C c;
            build(c, keys);
            long since = 0;
            for (long r = 0; r < reps; ++r) {
                auto t0 = bench::Clock::now();
                c.clear();
                build(c, keys);
                t.op += bench::seconds_since(t0);
                t.elements += n;
                since += n;
                if (since >= 1'000'000 || r + 1 == reps) {
                    t.collect += collect();
                    since = 0;
                }
            }
        } else if (op == "churn") {
            C c;
            constexpr long Window = 1000;
            for (long k = 0; k < Window; ++k) {
                add(c, k);
            }
            auto t0 = bench::Clock::now();
            for (long k = Window; k < Window + n; ++k) {
                add(c, k);
                if constexpr (is_keyed<C>) {
                    c.erase(k - Window);
                } else {
                    c.pop_front();
                }
            }
            t.op = bench::seconds_since(t0);
            t.elements = n;
            t.collect = collect();
        } else {
            std::fprintf(stderr, "unknown op %s\n", op.c_str());
            std::exit(2);
        }
        return t;
    }
}

int main(int argc, char** argv) {
    std::string kind = argc > 1 ? argv[1] : "map";
    std::string op = argc > 2 ? argv[2] : "insert";
    long n = argc > 3 ? std::atol(argv[3]) : 1'000'000;
    sgcl::collector::force_collect(true);
    auto t0 = bench::Clock::now();
    Times t;
    if (kind == "map") t = run<sgcl::map<long, Val>>(op, n);
    else if (kind == "set") t = run<sgcl::set<long>>(op, n);
    else if (kind == "sorted_map") t = run<sgcl::sorted_map<long, Val>>(op, n);
    else if (kind == "list") t = run<sgcl::list<Val>>(op, n);
    else if (kind == "forward_list") t = run<sgcl::forward_list<Val>>(op, n);
    else {
        std::fprintf(stderr, "unknown container %s\n", kind.c_str());
        return 2;
    }
    double wall = bench::seconds_since(t0);
    double op_ns = t.op * 1e9 / (double)t.elements;
    double collect_ns = t.collect * 1e9 / (double)t.elements;
    std::printf("%s %s n=%ld op_ns=%.2f collect_ns=%.2f total_ns=%.2f wall=%.2fs cpu=%.2fs rss=%.1fMB\n", kind.c_str(), op.c_str(), n, op_ns, collect_ns, op_ns + collect_ns, wall, bench::cpu_seconds(), peak_rss_mb());
}
