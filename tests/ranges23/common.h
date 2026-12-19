//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of the C++23 ranges share (DESIGN 528). The same sources
// make three programs (tests/CMakeLists.txt): tests_ranges (C++20, every
// item the library's own), tests_ranges23 (C++23: the standard's where its
// macro is defined, the own elsewhere) and tests_ranges23_own (C++23 and
// SGCL_RANGES_OWN: every item own, and the standard's, where the build has
// it, run beside it on the same input as the oracle: SGCL_R23_ORACLE).
//
// The expected values are worked out by hand from the C++23 wording, the
// comment beside each says how.
#pragma once

#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/ranges.h>
#include <sgcl/core/utility.h>

#include <array>
#include <deque>
#include <forward_list>
#include <list>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// In the own program, the standard's item is the oracle where the build has it
#if defined(SGCL_RANGES_OWN) && __cplusplus > 202002L
#define SGCL_R23_ORACLE 1
#else
#define SGCL_R23_ORACLE 0
#endif

namespace r23 {
    using namespace sgcl;

    // A single-pass range of 0, 1, ..., n - 1 (not sized, not common)
    inline sgcl::generator<int> numbers(int n) {
        for (int i : sgcl::range(n)) {
            co_yield i;
        }
    }

    // An element in a form that compares: a range as a vector of its
    // elements' forms, a tuple-like (the zip proxy, a pair) as a tuple of
    // its elements' forms, anything else as its value
    template<class E>
    auto element_value(E&& e) {
        using D = std::remove_cvref_t<E>;
        if constexpr (std::ranges::input_range<D> && !std::convertible_to<const D&, std::string_view>) {
            std::vector<decltype(element_value(*std::ranges::begin(e)))> out;
            for (auto&& x : e) {
                out.push_back(element_value(std::forward<decltype(x)>(x)));
            }
            return out;
        } else if constexpr (requires { typename std::tuple_size<D>::type; }) {
            return std::apply([](auto&&... x) { return std::make_tuple(element_value(std::forward<decltype(x)>(x))...); }, std::forward<E>(e));
        } else if constexpr (std::convertible_to<const D&, std::string_view>) {
            return std::string(std::string_view(e));
        } else {
            return D(std::forward<E>(e));
        }
    }

    template<class R>
    auto values(R&& r) {
        std::vector<decltype(element_value(*std::ranges::begin(r)))> out;
        for (auto&& e : r) {
            out.push_back(element_value(std::forward<decltype(e)>(e)));
        }
        return out;
    }

    // The same walked from the back
    template<class R>
    auto reverse_values(R&& r) {
        std::vector<decltype(element_value(*std::ranges::begin(r)))> out;
        auto first = std::ranges::begin(r);
        auto it = std::ranges::next(first, std::ranges::end(r));
        while (it != first) {
            --it;
            out.push_back(element_value(*it));
        }
        return out;
    }

    // A multi-pass range checked against the elements it must give: forward,
    // backward when it can, by index and distance when it is random access
    template<class R, class V>
    void expect_elements(R&& r, const std::vector<V>& expected) {
        EXPECT_EQ(values(r), expected);
        if constexpr (std::ranges::sized_range<R>) {
            EXPECT_EQ(size_t(std::ranges::size(r)), expected.size());
        }
        if constexpr (std::ranges::bidirectional_range<R>) {
            std::vector<V> back(expected.rbegin(), expected.rend());
            EXPECT_EQ(reverse_values(r), back);
        }
        if constexpr (std::ranges::random_access_range<R>) {
            auto first = std::ranges::begin(r);
            for (size_t k = 0; k < expected.size(); ++k) {
                EXPECT_EQ(element_value(first[std::ranges::range_difference_t<R>(k)]), expected[k]) << "index " << k;
                EXPECT_EQ(element_value(*(first + std::ranges::range_difference_t<R>(k))), expected[k]) << "index " << k;
            }
            if constexpr (std::sized_sentinel_for<std::ranges::sentinel_t<R>, std::ranges::iterator_t<R>>) {
                EXPECT_EQ(size_t(std::ranges::end(r) - first), expected.size());
            }
        }
    }

    // Two ranges of the same elements walked the same ways (the oracle)
    template<class A, class B>
    void expect_same(A&& a, B&& b) {
        auto expected = values(b);
        expect_elements(a, expected);
    }

    // The properties the wording gives a view, compared with the oracle's
    template<class A, class B>
    constexpr bool same_properties() {
        return std::ranges::input_range<A> == std::ranges::input_range<B>
            && std::ranges::forward_range<A> == std::ranges::forward_range<B>
            && std::ranges::bidirectional_range<A> == std::ranges::bidirectional_range<B>
            && std::ranges::random_access_range<A> == std::ranges::random_access_range<B>
            && std::ranges::sized_range<A> == std::ranges::sized_range<B>
            && std::ranges::common_range<A> == std::ranges::common_range<B>
            && std::ranges::borrowed_range<A> == std::ranges::borrowed_range<B>
            && std::ranges::range<const A> == std::ranges::range<const B>;
    }

    using ints = std::vector<int>;
    using pairs = std::vector<std::tuple<int, int>>;
}
