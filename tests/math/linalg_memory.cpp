//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of linalg.h's results and factorizations per element of the
// input (EXPECT_MEMORY_LINEAR: n² elements, n of 64 and 128; managed memory
// is counted in Debug builds, so these run there). What each one holds:
//   - a product: its result, 8 bytes an element, and the packed panels
//     (freed before it returns);
//   - lu: a copy of the matrix (8) and O(n) pivots; cholesky: its L (8);
//     qr: a copy (8) and O(n); svd: the copy that becomes U (8), Uᵀ while it
//     iterates (8) and V (8) for a square matrix; eigen_symmetric: one copy
//     that becomes the vectors (8); eigen: H and Z (16) and the complex
//     vectors (16);
// the bounds twice that and a little: the managed heap gives a large block
// pages of its own, and a block of 32 KB measured 67 KB (Debug's counters,
// LinalgMemory.MatrixCostsItsElements below shows it for a matrix alone).
// Then the quadrature's heap of intervals: at most max_intervals of 40
// bytes, whatever the integrand.
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/common/memory_meter.h>

#include <cmath>
#include <random>
#include <utility>

namespace {
    // a matrix of `elements` (a square: n²) standard normal values
    math::matrix square(size_t elements) {
        const size_t n = size_t(std::llround(std::sqrt(double(elements))));
        std::mt19937_64 g(n);
        std::normal_distribution<double> d;
        math::matrix m(n, n);
        for (size_t i = 0; i < m.size(); ++i) {
            m.data()[i] = d(g);
        }
        for (size_t i = 0; i < n; ++i) {
            m(i, i) += double(n);   // positive definite after the symmetrizing below where it matters
        }
        return m;
    }

    math::matrix symmetric(size_t elements) {
        math::matrix m = square(elements);
        return m + m.transposed();
    }

    const memory_linearity::Options options(double per_element) {
        return memory_linearity::Options{.n = 4096, .factor = 4, .peak_per_unit = per_element, .allocated_per_unit = 2 * per_element + 16};
    }
}

TEST(LinalgMemory, MatrixCostsItsElements) {
    EXPECT_MEMORY_LINEAR(square, [](const math::matrix& a) { return math::matrix(a.rows(), a.columns()).size(); }, options(20));
}

TEST(LinalgMemory, ProductCostsItsResult) {
    // the result (8 B, rounded as above) and the packed panels: B's k × n (8 B an element
    // below 256 columns), A's 96 × k
    EXPECT_MEMORY_LINEAR(square, [](const math::matrix& a) { return (a * a).size(); }, options(40));
}

TEST(LinalgMemory, SplitProductPacksALaneAtATime) {
    // A of rows × 256 times B 256 × 8, split over the workers (from 32 row
    // blocks of 96: a task per block): each lane packs its own 96 × 256
    // block of A (192 KB a lane, whatever the rows), so a row costs its
    // result's 8 doubles (64 B and the managed heap's rounding); the whole
    // packed slice of A was 2048 B a row more (review L1: 402.9 MB for A of
    // 200 000 rows)
    auto gen = [](size_t rows) {
        std::mt19937_64 g(rows);
        std::normal_distribution<double> d;
        std::pair<math::matrix, math::matrix> ab{math::matrix(rows, 256), math::matrix(256, 8)};
        for (size_t i = 0; i < ab.first.size(); ++i) {
            ab.first.data()[i] = d(g);
        }
        for (size_t i = 0; i < ab.second.size(); ++i) {
            ab.second.data()[i] = d(g);
        }
        return ab;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::pair<math::matrix, math::matrix>& ab) { return (ab.first * ab.second).size(); },
                         memory_linearity::Options{.n = 4096, .factor = 4, .peak_per_unit = 200, .allocated_per_unit = 400});
}

TEST(LinalgMemory, FactorizationsHoldACopy) {
    EXPECT_MEMORY_LINEAR(square, [](const math::matrix& a) { return math::lu(a).factors().size(); }, options(24));
    EXPECT_MEMORY_LINEAR(symmetric, [](const math::matrix& a) { return math::cholesky(a).l().size(); }, options(24));
    EXPECT_MEMORY_LINEAR(square, [](const math::matrix& a) { return math::qr(a).rank(); }, options(24));
}

TEST(LinalgMemory, DecompositionsHoldTheirFactors) {
    EXPECT_MEMORY_LINEAR(square, [](const math::matrix& a) { return math::svd(a).u().size(); }, options(64));
    EXPECT_MEMORY_LINEAR(symmetric, [](const math::matrix& a) { return math::eigen_symmetric(a).vectors().size(); }, options(24));
    EXPECT_MEMORY_LINEAR(square, [](const math::matrix& a) { return math::eigen(a).values().size(); }, options(72));
}

TEST(IntegrateMemory, IntervalsBoundedByTheOption) {
    // a tolerance of 0, which no estimate meets (each carries at least 50 ε
    // of its magnitude): the heap grows to max_intervals and the run stops
    // there; its bytes follow the option, not the integrand. 40 B a piece
    // in a vector grown by doubling (no reserve ahead of need: review M8):
    // a reallocation holds the old and the new block, up to 3 × 40 B a
    // piece at that moment, and the blocks allocated sum to under 4 × 40
    auto gen = [](size_t n) { return n; };
    EXPECT_MEMORY_LINEAR(gen, [](size_t n) {
        auto r = math::integrate([](double x) { return std::sin(x); }, 0, 100,
                                 {.abs_tolerance = 0, .rel_tolerance = 0, .max_intervals = uint32_t(n)});
        return r.has_value();
    }, memory_linearity::Options{.n = 2000, .peak_per_unit = 120, .allocated_per_unit = 160});
}
