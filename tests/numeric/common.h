//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of core's numeric items share (DESIGN 528, 611). The same
// sources make three programs (tests/CMakeLists.txt): tests_numeric (C++20,
// every item the library's own), tests_numeric26 (C++26: the standard's
// mdspan and saturating arithmetic where their macros are defined, the own
// elsewhere) and tests_numeric26_own (C++26 and SGCL_NUMERIC_OWN: every item
// own, and the standard's, where the build has it, run beside it on the
// same input as the oracle: SGCL_NUMERIC_ORACLE).
//
// Expected values come from the definitions: the exact result in a wider
// type (__int128, double) and the standard's or IEEE 754's rule applied to
// it by hand, the comment beside each says how.
#pragma once

#include <tests/types.h>
#include <sgcl/core/float16.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/utility.h>

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(SGCL_NUMERIC_OWN) && __cplusplus > 202002L
#define SGCL_NUMERIC_ORACLE 1
#include <numeric>
#if defined(__cpp_lib_mdspan)
#include <mdspan>
#endif
#else
#define SGCL_NUMERIC_ORACLE 0
#endif

namespace numeric_test {
    using i128 = __int128;

    // The limits of T as __int128
    template<class T>
    constexpr i128 low() {
        return i128(std::numeric_limits<T>::min());
    }

    template<class T>
    constexpr i128 high() {
        return i128(std::numeric_limits<T>::max());
    }

    // [numeric.sat.func]: the exact value if T holds it, else the limit of
    // T nearest to it
    template<class T>
    constexpr T clamp_exact(i128 v) {
        return v < low<T>() ? std::numeric_limits<T>::min() : v > high<T>() ? std::numeric_limits<T>::max() : T(v);
    }

    // x * y exact in __int128; two 64-bit values whose product passes it
    // (2^64 - 1 squared) give a value past every 64-bit type's limit on the
    // product's side, which clamps and refuses alike
    template<class T>
    i128 product(T x, T y) {
        i128 p;
        if (__builtin_mul_overflow(i128(x), i128(y), &p)) {
            return (x < 0) != (y < 0) ? low<int64_t>() * 4 : high<uint64_t>() * 4;
        }
        return p;
    }

    // A 128-bit integer as text (the streams take none)
    inline std::string text(i128 v) {
        if (v == 0) {
            return "0";
        }
        const bool negative = v < 0;
        unsigned __int128 u = negative ? (unsigned __int128)0 - (unsigned __int128)v : (unsigned __int128)v;
        std::string s;
        for (; u; u /= 10) {
            s.insert(s.begin(), char('0' + int(u % 10)));
        }
        return negative ? "-" + s : s;
    }

    // Values of T at its edges and around zero: MIN, MIN + 1, -1, 0, 1,
    // MAX - 1, MAX and a few between
    template<class T>
    std::vector<T> edges() {
        std::vector<T> out;
        const i128 lo = low<T>();
        const i128 hi = high<T>();
        for (i128 v : {lo, lo + 1, lo + 2, lo / 2, i128(-3), i128(-2), i128(-1), i128(0), i128(1), i128(2), i128(3), hi / 2, hi / 2 + 1, hi - 2, hi - 1, hi,
                       i128(255), i128(256), i128(65535), i128(65536), i128(2147483647), i128(2147483648LL), i128(UINT32_MAX)}) {
            if (v >= lo && v <= hi) {
                out.push_back(T(v));
            }
        }
        return out;
    }
}
