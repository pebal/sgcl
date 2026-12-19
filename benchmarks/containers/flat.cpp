//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The flat map against Go's sorted slices (benchmarks/go/flat) and, when
// this file is compiled as C++23 with a library that has <flat_map>,
// std::flat_map:
//   flat <sgcl|std> [n=100000] [inserts=20000]
// n random long keys (some equal) with long values: build (the map made
// from the two vectors, sorted and the duplicates dropped), find (n
// lookups of random keys, half of them present), iterate (the sum of the
// values), and insert (keys inserted one at a time into an empty map,
// `inserts` of them: every insertion moves the elements after it). One
// line, ns per element of each case; the best of three rounds.
#include <benchmarks/common.h>
#include <sgcl/core.h>

#include <cstdio>
#include <random>
#include <vector>

#if __cplusplus > 202002L && __has_include(<flat_map>)
#include <flat_map>
#define SGCL_BENCH_STD_FLAT 1
#else
#define SGCL_BENCH_STD_FLAT 0
#endif

namespace {
    long sink = 0;

    // keys from a generator every variant (and Go's) draws the same way:
    // a 64-bit LCG, the key its high bits modulo 2n
    struct Keys {
        std::vector<long> build, probe, inserts;

        Keys(long n, long inserts_n) {
            unsigned long long s = 88172645463325252ull;
            auto next = [&] {
                s = s * 6364136223846793005ull + 1442695040888963407ull;
                return long((s >> 33) % (unsigned long long)(2 * n));
            };
            for (long i = 0; i < n; ++i) {
                build.push_back(next());
            }
            for (long i = 0; i < n; ++i) {
                probe.push_back(next());
            }
            for (long i = 0; i < inserts_n; ++i) {
                inserts.push_back(next());
            }
        }
    };

    template<class Map, class Make, class Find>
    void run(const char* variant, const Keys& k, Make make, Find find) {
        double best[4] = {1e9, 1e9, 1e9, 1e9};
        const auto n = double(k.build.size());
        for (int rep = 0; rep < 3; ++rep) {
            auto t0 = bench::Clock::now();
            Map m = make();
            double t[4];
            t[0] = bench::seconds_since(t0) / n;
            t0 = bench::Clock::now();
            for (long key : k.probe) {
                sink += find(m, key);
            }
            t[1] = bench::seconds_since(t0) / double(k.probe.size());
            t0 = bench::Clock::now();
            for (int r = 0; r < 10; ++r) {
                for (const auto& [key, value] : m) {
                    sink += value;
                }
            }
            t[2] = bench::seconds_since(t0) / (10 * double(m.size()));
            t0 = bench::Clock::now();
            Map ins;
            for (long key : k.inserts) {
                ins.emplace(key, key);
            }
            sink += long(ins.size());
            t[3] = bench::seconds_since(t0) / double(k.inserts.size());
            for (int i = 0; i < 4; ++i) {
                best[i] = std::min(best[i], t[i]);
            }
        }
        std::printf("flat %s n=%zu build=%.2f find=%.2f iterate=%.3f insert=%.2f ns/op=%.2f\n", variant, k.build.size(),
                    best[0] * 1e9, best[1] * 1e9, best[2] * 1e9, best[3] * 1e9, best[1] * 1e9);
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    long n = argc > 2 ? std::atol(argv[2]) : 100000;
    long inserts = argc > 3 ? std::atol(argv[3]) : 20000;
    Keys keys(n, inserts);
    if (!std::strcmp(variant, "sgcl")) {
        using Map = sgcl::flat_map<long, long>;
        run<Map>(variant, keys, [&] {
            sgcl::vector<long> k(keys.build.begin(), keys.build.end());
            sgcl::vector<long> v(keys.build.begin(), keys.build.end());
            return Map(std::move(k), std::move(v));
        }, [](const Map& m, long key) {
            auto it = m.find(key);
            return it == m.end() ? 0 : it->second;
        });
#if SGCL_BENCH_STD_FLAT
    } else if (!std::strcmp(variant, "std")) {
        using Map = std::flat_map<long, long>;
        run<Map>(variant, keys, [&] {
            std::vector<long> k(keys.build.begin(), keys.build.end());
            std::vector<long> v(keys.build.begin(), keys.build.end());
            return Map(std::move(k), std::move(v));
        }, [](const Map& m, long key) {
            auto it = m.find(key);
            return it == m.end() ? 0 : it->second;
        });
#endif
    } else {
        std::fprintf(stderr, "unknown variant %s\n", variant);
        return 1;
    }
    return sink == 42 ? 1 : 0;
}
