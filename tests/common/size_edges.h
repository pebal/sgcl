//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The values a size, a count, an offset or a length parameter is tried with
// (RULES 7, "Boundaries": size and value limits of the type, overflow;
// package 1272a, DESIGN 1267, the class "integer wrap"), and the form of the
// test that tries a public function with each:
//
//     sgcl_test::for_each_size_edge<size_t>({v.size(), v.max_size()}, [&](size_t n) {
//         if (n > v.max_size() - v.size()) {
//             EXPECT_THROW(v.insert(v.end(), n, 7), std::length_error);   // what the page says
//             EXPECT_EQ(v.size(), 3u);                                     // and the object as it was
//         } else if (n <= sgcl_test::size_edge_affordable) {
//             ...                                                          // the documented result
//         }
//     });
//
// The edges of the type T: 0, 1, 2; its maximum and the two below it; the
// half range and its neighbours (2^(N-1) - 1, 2^(N-1), 2^(N-1) + 1 for an
// unsigned type, max / 2 and max / 2 + 1 for a signed one); 2^31 and 2^32
// with their neighbours where T is wider; for a signed type also the
// negatives of these and its minimum with the one above it. Each anchor the
// test gives (the object's size, max_size(), a limit of the page) adds the
// values where a sum or a difference with it turns: a - 1, a, a + 1 and
// max - a - 1, max - a, max - a + 1, the last three the counts whose sum with
// a passes the maximum. Every value is computed without wrapping, so the
// helper itself is quiet in the integer-overflow build (the preset
// agent-overflow, docs/tools/overflow_checks.md), where a wrap inside the
// function under test ends the program with the line that wrapped.
//
// What the test expects is the function's page, never "it did not crash": the
// logic exception of RULES 4 "Errors" (a length_error, an out_of_range), a
// refusal through expected, or the documented result, and after a refusal the
// object as it was. A value the page answers with an allocation of its size
// is tried only up to size_edge_affordable; above it the test leaves the call
// out (refused managed memory ends the program, RULES 5), so a branch of the
// test names which values reach it, and the test asserts that its refusing
// branch was reached at all (count_size_edges).
#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace sgcl_test {
    // The largest count a size-edge test actually allocates for: 1 MiB of
    // elements, so that a test of every edge stays within milliseconds and
    // megabytes on every machine
    inline constexpr std::uint64_t size_edge_affordable = std::uint64_t(1) << 20;

    // The edges of T and of each anchor, sorted, each once
    template<std::integral T>
    std::vector<T> size_edges(std::initializer_list<T> anchors = {}) {
        using L = std::numeric_limits<T>;
        std::vector<T> out;
        // a + d when it does not wrap, nothing otherwise
        auto add = [&](T a, long long d) {
            if (d >= 0) {
                bool below_zero = false;
                if constexpr (L::is_signed) {
                    below_zero = a < 0;   // max - a would pass the type; a small d fits
                }
                if (below_zero || T(L::max() - a) >= T(d)) {
                    out.push_back(T(a + T(d)));
                }
            } else {
                T m = T(-(d + 1)) + T(1);
                if constexpr (L::is_signed) {
                    if (a >= T(L::min() + m)) {
                        out.push_back(T(a - m));
                    }
                } else if (a >= m) {
                    out.push_back(T(a - m));
                }
            }
        };
        auto around = [&](T a) {
            add(a, -1);
            out.push_back(a);
            add(a, 1);
        };
        around(T(0));
        add(T(0), 2);
        around(L::max());
        add(L::max(), -2);
        if constexpr (L::is_signed) {
            around(T(L::max() / 2));
            around(L::min());
            add(T(0), -2);
            around(T(-(L::max() / 2)));
        } else {
            around(T(L::max() / 2 + 1));   // 2^(N-1)
        }
        if constexpr (L::digits > 31) {
            around(T(std::uint64_t(1) << 31));
            if constexpr (L::is_signed) {
                around(T(-(std::int64_t(1) << 31)));
            }
        }
        if constexpr (L::digits > 32) {
            around(T(std::uint64_t(1) << 32));
            if constexpr (L::is_signed) {
                around(T(-(std::int64_t(1) << 32)));
            }
        }
        for (T a : anchors) {
            around(a);
            if constexpr (!L::is_signed) {
                T rest = T(L::max() - a);   // the largest count whose sum with a fits
                around(rest);
            } else if (a >= 0) {
                around(T(L::max() - a));
            } else {
                around(T(L::min() - a));
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    // Calls f with each edge, the value named in a failure's trace
    template<std::integral T, class F>
    void for_each_size_edge(std::initializer_list<T> anchors, F&& f) {
        for (T v : size_edges<T>(anchors)) {
            SCOPED_TRACE(::testing::Message() << "size edge " << v);
            f(v);
        }
    }

    template<std::integral T, class F>
    void for_each_size_edge(F&& f) {
        for_each_size_edge<T>({}, static_cast<F&&>(f));
    }

    // How many edges a predicate takes, for a test's assertion that a branch
    // was reached (a refusal branch that no value reaches tests nothing)
    template<std::integral T, class P>
    std::size_t count_size_edges(std::initializer_list<T> anchors, P&& p) {
        std::size_t n = 0;
        for (T v : size_edges<T>(anchors)) {
            n += p(v) ? 1 : 0;
        }
        return n;
    }
}
