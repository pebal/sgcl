//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The C++23 views and algorithms of sgcl/core/ranges.h (DESIGN 528) against
// the standard library's and a hand-written loop, the zero-overhead
// reference. Built in C++23 with SGCL_RANGES_OWN (benchmarks/CMakeLists.txt):
// the library's own items and the standard's in one binary.
//   ranges <sgcl|std|loop> <case>
// `std` exists for a case whose item the standard library has (its
// feature-test macro); with Apple's libc++ 21 that is to, chunk_by,
// join_with, repeat, as_rvalue, contains, starts_with, ends_with,
// find_last, iota. The others have their std column from a build of this
// source with Homebrew's LLVM (libc++ 23) or only the loop. Prints
// `case=... ns/op=...`, the time per element of the input, the least of
// five runs of about 0.2 s each.
#define SGCL_RANGES_OWN 1

#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <numeric>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    volatile long long sink;

    std::vector<int> numbers(size_t n) {
        std::vector<int> v(n);
        unsigned x = 12345;
        for (auto& e : v) {
            x = x * 1103515245u + 12345u;
            e = int(x >> 20) % 64;
        }
        return v;
    }

    // ns per element of `work`, which handles `elements` each call: the
    // least of five runs of about 0.2 s
    template<class F>
    double measure(size_t elements, F work) {
        work();   // warm: the first touch of the buffers and tables
        double best = 1e300;
        for (int run = 0; run < 5; ++run) {
            size_t calls = 0;
            auto t0 = bench::Clock::now();
            double s = 0;
            do {
                work();
                ++calls;
                s = bench::seconds_since(t0);
            } while (s < 0.2);
            best = std::min(best, s / double(calls) / double(elements) * 1e9);
        }
        return best;
    }

    const size_t N = 1 << 20;

    bool run(const char* variant, const char* name) {
        const bool own = !std::strcmp(variant, "sgcl");
        const bool st = !std::strcmp(variant, "std");
        const bool loop = !std::strcmp(variant, "loop");
        auto a = numbers(N);
        auto b = numbers(N);
        double ns = -1;
        auto is = [&](const char* c) { return !std::strcmp(name, c); };
        if (is("to_vector_sized")) {
            if (own) ns = measure(N, [&] { auto v = a | ranges::to<sgcl::vector<int>>(); sink = v[N - 1]; });
#if defined(__cpp_lib_ranges_to_container)
            if (st) ns = measure(N, [&] { auto v = a | std::ranges::to<sgcl::vector<int>>(); sink = v[N - 1]; });
#endif
            if (loop) ns = measure(N, [&] { sgcl::vector<int> v(a.begin(), a.end()); sink = v[N - 1]; });
        } else if (is("to_vector_filter")) {
            auto odd = [](int x) { return x & 1; };
            if (own) ns = measure(N, [&] { auto v = a | views::filter(odd) | ranges::to<sgcl::vector<int>>(); sink = v.size(); });
#if defined(__cpp_lib_ranges_to_container)
            if (st) ns = measure(N, [&] { auto v = a | std::views::filter(odd) | std::ranges::to<sgcl::vector<int>>(); sink = v.size(); });
#endif
            if (loop) ns = measure(N, [&] { sgcl::vector<int> v; for (int x : a) { if (odd(x)) { v.push_back(x); } } sink = v.size(); });
        } else if (is("zip2_dot")) {
            if (own) ns = measure(N, [&] { long long s = 0; for (auto [x, y] : views::zip(a, b)) { s += x * y; } sink = s; });
#if defined(__cpp_lib_ranges_zip)
            if (st) ns = measure(N, [&] { long long s = 0; for (auto [x, y] : std::views::zip(a, b)) { s += x * y; } sink = s; });
#endif
            if (loop) ns = measure(N, [&] { long long s = 0; for (size_t i = 0; i < N; ++i) { s += a[i] * b[i]; } sink = s; });
        } else if (is("zip_sort")) {
            const size_t n = N / 16;
            if (own) ns = measure(n, [&] { std::vector<int> k(a.begin(), a.begin() + n), v(b.begin(), b.begin() + n); std::ranges::sort(views::zip(k, v)); sink = k[0]; });
#if defined(__cpp_lib_ranges_zip)
            if (st) ns = measure(n, [&] { std::vector<int> k(a.begin(), a.begin() + n), v(b.begin(), b.begin() + n); std::ranges::sort(std::views::zip(k, v)); sink = k[0]; });
#endif
            if (loop) ns = measure(n, [&] { std::vector<std::pair<int, int>> p(n); for (size_t i = 0; i < n; ++i) { p[i] = {a[i], b[i]}; } std::sort(p.begin(), p.end()); sink = p[0].first; });
        } else if (is("enumerate_sum")) {
            if (own) ns = measure(N, [&] { long long s = 0; for (auto [i, x] : views::enumerate(a)) { s += i * x; } sink = s; });
#if defined(__cpp_lib_ranges_enumerate)
            if (st) ns = measure(N, [&] { long long s = 0; for (auto [i, x] : std::views::enumerate(a)) { s += i * x; } sink = s; });
#endif
            if (loop) ns = measure(N, [&] { long long s = 0; for (size_t i = 0; i < N; ++i) { s += (long long)i * a[i]; } sink = s; });
        } else if (is("pairwise_diff")) {
            auto d = [](int x, int y) { return y - x; };
            if (own) ns = measure(N, [&] { long long s = 0; for (int v : a | views::pairwise_transform(d)) { s += v; } sink = s; });
#if defined(__cpp_lib_ranges_zip)
            if (st) ns = measure(N, [&] { long long s = 0; for (int v : a | std::views::pairwise_transform(d)) { s += v; } sink = s; });
#endif
            if (loop) ns = measure(N, [&] { long long s = 0; for (size_t i = 0; i + 1 < N; ++i) { s += a[i + 1] - a[i]; } sink = s; });
        } else if (is("chunk16_sum")) {
            if (own) ns = measure(N, [&] { long long s = 0; for (auto c : a | views::chunk(16)) { for (int x : c) { s += x; } } sink = s; });
#if defined(__cpp_lib_ranges_chunk)
            if (st) ns = measure(N, [&] { long long s = 0; for (auto c : a | std::views::chunk(16)) { for (int x : c) { s += x; } } sink = s; });
#endif
            if (loop) ns = measure(N, [&] { long long s = 0; for (size_t i = 0; i < N; i += 16) { for (size_t j = i; j < std::min(N, i + 16); ++j) { s += a[j]; } } sink = s; });
        } else if (is("slide4_sum")) {
            if (own) ns = measure(N, [&] { long long s = 0; for (auto w : a | views::slide(4)) { s += w[0] + w[3]; } sink = s; });
#if defined(__cpp_lib_ranges_slide)
            if (st) ns = measure(N, [&] { long long s = 0; for (auto w : a | std::views::slide(4)) { s += w[0] + w[3]; } sink = s; });
#endif
            if (loop) ns = measure(N, [&] { long long s = 0; for (size_t i = 0; i + 4 <= N; ++i) { s += a[i] + a[i + 3]; } sink = s; });
        } else if (is("chunk_by_runs")) {
            if (own) ns = measure(N, [&] { long long s = 0; for (auto r : a | views::chunk_by(std::ranges::less())) { s += std::ranges::distance(r); } sink = s; });
#if defined(__cpp_lib_ranges_chunk_by)
            if (st) ns = measure(N, [&] { long long s = 0; for (auto r : a | std::views::chunk_by(std::ranges::less())) { s += std::ranges::distance(r); } sink = s; });
#endif
            if (loop) ns = measure(N, [&] { long long s = 1; for (size_t i = 1; i < N; ++i) { s += !(a[i - 1] < a[i]); } sink = s; });
        } else if (is("stride3_sum")) {
            if (own) ns = measure(N / 3, [&] { long long s = 0; for (int x : a | views::stride(3)) { s += x; } sink = s; });
#if defined(__cpp_lib_ranges_stride)
            if (st) ns = measure(N / 3, [&] { long long s = 0; for (int x : a | std::views::stride(3)) { s += x; } sink = s; });
#endif
            if (loop) ns = measure(N / 3, [&] { long long s = 0; for (size_t i = 0; i < N; i += 3) { s += a[i]; } sink = s; });
        } else if (is("join_with_strings")) {
            std::vector<std::string> words;
            for (size_t i = 0; i < N / 8; ++i) {
                words.push_back(std::string(size_t(a[i] % 12), 'x'));
            }
            if (own) ns = measure(N / 8, [&] { auto s = words | views::join_with(',') | ranges::to<std::string>(); sink = (long long)s.size(); });
#if defined(__cpp_lib_ranges_join_with)
            if (st) ns = measure(N / 8, [&] { auto s = words | std::views::join_with(',') | std::ranges::to<std::string>(); sink = (long long)s.size(); });
#endif
            if (loop) ns = measure(N / 8, [&] { std::string s; bool first = true; for (auto& w : words) { if (!first) { s += ','; } s += w; first = false; } sink = (long long)s.size(); });
        } else if (is("cartesian_1k_1k")) {
            std::vector<int> x(a.begin(), a.begin() + 1024), y(b.begin(), b.begin() + 1024);
            if (own) ns = measure(1 << 20, [&] { long long s = 0; for (auto [p, q] : views::cartesian_product(x, y)) { s += p ^ q; } sink = s; });
#if defined(__cpp_lib_ranges_cartesian_product)
            if (st) ns = measure(1 << 20, [&] { long long s = 0; for (auto [p, q] : std::views::cartesian_product(x, y)) { s += p ^ q; } sink = s; });
#endif
            if (loop) ns = measure(1 << 20, [&] { long long s = 0; for (int p : x) { for (int q : y) { s += p ^ q; } } sink = s; });
        } else if (is("repeat_take_fill")) {
            if (own) ns = measure(N, [&] { auto v = views::repeat(7, long(N)) | ranges::to<sgcl::vector<int>>(); sink = v[0]; });
#if defined(__cpp_lib_ranges_repeat)
            if (st) ns = measure(N, [&] { auto v = std::views::repeat(7, long(N)) | std::ranges::to<sgcl::vector<int>>(); sink = v[0]; });
#endif
            if (loop) ns = measure(N, [&] { sgcl::vector<int> v(N, 7); sink = v[0]; });
        } else if (is("contains")) {
            if (own) ns = measure(N, [&] { sink = ranges::contains(a, 99); });
#if defined(__cpp_lib_ranges_contains)
            if (st) ns = measure(N, [&] { sink = std::ranges::contains(a, 99); });
#endif
            if (loop) ns = measure(N, [&] { sink = std::find(a.begin(), a.end(), 99) != a.end(); });
        } else if (is("ends_with")) {
            std::vector<int> tail(a.end() - 1000, a.end());
            if (own) ns = measure(1000, [&] { sink = ranges::ends_with(a, tail); });
#if defined(__cpp_lib_ranges_starts_ends_with)
            if (st) ns = measure(1000, [&] { sink = std::ranges::ends_with(a, tail); });
#endif
            if (loop) ns = measure(1000, [&] { sink = std::equal(a.end() - 1000, a.end(), tail.begin()); });
        } else if (is("find_last")) {
            auto copy = a;
            copy[0] = 99;
            if (own) ns = measure(N, [&] { sink = ranges::find_last(copy, 99).begin() - copy.begin(); });
#if defined(__cpp_lib_ranges_find_last)
            if (st) ns = measure(N, [&] { sink = std::ranges::find_last(copy, 99).begin() - copy.begin(); });
#endif
            if (loop) ns = measure(N, [&] { auto it = std::find(copy.rbegin(), copy.rend(), 99); sink = copy.rend() - it; });
        } else if (is("fold_left")) {
            if (own) ns = measure(N, [&] { sink = ranges::fold_left(a, 0LL, std::plus<>()); });
#if defined(__cpp_lib_ranges_fold)
            if (st) ns = measure(N, [&] { sink = std::ranges::fold_left(a, 0LL, std::plus<>()); });
#endif
            if (loop) ns = measure(N, [&] { sink = std::accumulate(a.begin(), a.end(), 0LL); });
        } else if (is("fold_right")) {
            if (own) ns = measure(N, [&] { sink = ranges::fold_right(a, 0LL, [](int x, long long s) { return s * 3 + x; }); });
#if defined(__cpp_lib_ranges_fold)
            if (st) ns = measure(N, [&] { sink = std::ranges::fold_right(a, 0LL, [](int x, long long s) { return s * 3 + x; }); });
#endif
            if (loop) ns = measure(N, [&] { long long s = 0; for (size_t i = N; i > 0; --i) { s = s * 3 + a[i - 1]; } sink = s; });
        } else if (is("iota")) {
            std::vector<int> out(N);
            if (own) ns = measure(N, [&] { ranges::iota(out, 0); sink = out[N - 1]; });
#if defined(__cpp_lib_ranges_iota)
            if (st) ns = measure(N, [&] { std::ranges::iota(out, 0); sink = out[N - 1]; });
#endif
            if (loop) ns = measure(N, [&] { std::iota(out.begin(), out.end(), 0); sink = out[N - 1]; });
        } else {
            return false;
        }
        if (ns < 0) {
            std::printf("%s case=%s none: the standard library of this build lacks it\n", variant, name);
        } else {
            std::printf("%s case=%s ns/op=%.3f\n", variant, name, ns);
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || !bench::has_variant(argv[1], {"sgcl", "std", "loop"})) {
        std::fprintf(stderr, "usage: ranges <sgcl|std|loop> <case>\n");
        return 2;
    }
    if (!run(argv[1], argv[2])) {
        std::fprintf(stderr, "ranges: no case %s\n", argv[2]);
        return 2;
    }
    return 0;
}
