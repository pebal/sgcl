//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A map of std walked in key order through detail::ValueOps' bool form
// (for_each_entry, sorted = true), which the base's tables have too, so that
// the base and a build of package 1511 run the same program: the base
// gathers the places and sorts them; since DESIGN 1511 each key is copied
// and each entry found again by its key (the found form, entry 1514).
//   value_ops_std sgcl <op> [n=16] [count]
//
//   std_map        a std::map<std::string, int64_t> of n entries, keys of 15
//                  characters ("key" and twelve digits, inside a
//                  std::string's inline ones), walked in key order
//   std_unordered  a std::unordered_map of the same entries, the same walk
//   std_map_own    the std::map walked in its own order (sorted = false): the
//                  control, the same code in both builds
//
// Prints nanoseconds per walk:
//   value_ops_std sgcl std_map 16 ns/op=...
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/detail/value_ops.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {
    using namespace sgcl;

    volatile int64_t sink;

    std::string key_of(long i) {
        char b[24];
        std::snprintf(b, sizeof b, "key%012ld", (i * 7919) % 1000003);
        return b;
    }

    bool add(void* ctx, std::string_view k, const void* v) {
        *static_cast<int64_t*>(ctx) += int64_t(k.size()) + *static_cast<const int64_t*>(v);
        return true;
    }

    template<class M>
    double walk(const M& m, bool sorted, long count) {
        const detail::ValueOps* o = detail::value_ops<M>();
        int64_t sum = 0;
        for (long r = 0; r < count / 10 + 1; ++r) {   // warm-up
            o->for_each_entry(&m, &sum, &add, sorted);
        }
        const auto t0 = std::chrono::steady_clock::now();
        for (long r = 0; r < count; ++r) {
            o->for_each_entry(&m, &sum, &add, sorted);
        }
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        sink = sum;
        return ns / double(count);
    }

    template<class M>
    M make(long n) {
        M m;
        for (long i = 0; i < n; ++i) {
            m.emplace(key_of(i), int64_t(i));
        }
        return m;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "std_map";
    const long n = argc > 3 ? std::atol(argv[3]) : 16;
    const bool known = !std::strcmp(op, "std_map") || !std::strcmp(op, "std_unordered") || !std::strcmp(op, "std_map_own");
    if (std::strcmp(variant, "sgcl") || !known || n < 0) {
        std::fprintf(stderr, "usage: value_ops_std sgcl std_map|std_unordered|std_map_own [n >= 0] [count]\n");
        return 2;
    }
    const long count = argc > 4 ? std::atol(argv[4]) : std::max(1L, 20'000'000L / (std::max(n, 1L) * 20));
    double ns = 0;
    if (!std::strcmp(op, "std_unordered")) {
        ns = walk(make<std::unordered_map<std::string, int64_t>>(n), true, count);
    } else {
        ns = walk(make<std::map<std::string, int64_t>>(n), !std::strcmp(op, "std_map"), count);
    }
    std::printf("sgcl op=%s n=%ld ns/op=%.2f\n", op, n, ns);
    return 0;
}
