//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Dense linear algebra (linalg.h) against numpy, scipy and mpmath
// (linalg_vectors.h, from tools/linalg_oracle.py: Accelerate's LAPACK and
// BLAS underneath numpy and scipy, mpmath at 60 digits for the exact
// answers of rounded ill-conditioned matrices). Results are compared within
// the error bounds of the methods (Higham, Accuracy and Stability; Golub and
// Van Loan), not digit by digit, since pivot choices and the order of sums
// may differ: a solution within c·n·ε / rcond of the reference, a backward
// error ‖A - LU‖ / ‖A‖ within c·n·ε, eigenvalues within c·n·ε·‖A‖₂,
// orthogonality ‖QᵀQ - I‖ within c·m·ε. Larger matrices than the vectors
// hold are made here from a fixed seed and checked by the same bounds
// (residuals need no reference). Then the boundaries of every public
// method: empty and 1 × 1 matrices, shape mismatches, singular and
// indefinite input, NaN and infinity, the text form, sizes past the
// address space; and the growth of the work with n (cubic, counted in
// instructions).
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/math/linalg_vectors.h>
#include <tests/common/linearity.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

namespace {
    using math::matrix;
    using cd = std::complex<double>;
    constexpr double eps = std::numeric_limits<double>::epsilon();

    matrix make(size_t r, size_t c, const std::vector<double>& v) {
        matrix m(r, c);
        for (size_t i = 0; i < r; ++i) {
            for (size_t j = 0; j < c; ++j) {
                m(i, j) = v[i * c + j];
            }
        }
        return m;
    }

    matrix random_matrix(size_t r, size_t c, uint32_t seed) {
        std::mt19937_64 g(seed);
        std::normal_distribution<double> d;
        matrix m(r, c);
        for (size_t i = 0; i < r; ++i) {
            for (size_t j = 0; j < c; ++j) {
                m(i, j) = d(g);
            }
        }
        return m;
    }

    std::vector<double> random_vector(size_t n, uint32_t seed) {
        std::mt19937_64 g(seed);
        std::normal_distribution<double> d;
        std::vector<double> v(n);
        for (auto& x : v) {
            x = d(g);
        }
        return v;
    }

    // The test's own products, in long double: an independent reference
    std::vector<long double> naive(const matrix& a, const matrix& b) {
        std::vector<long double> c(a.rows() * b.columns(), 0.0L);
        for (size_t i = 0; i < a.rows(); ++i) {
            for (size_t p = 0; p < a.columns(); ++p) {
                for (size_t j = 0; j < b.columns(); ++j) {
                    c[i * b.columns() + j] += (long double)a(i, p) * b(p, j);
                }
            }
        }
        return c;
    }

    double max_abs(const matrix& m) {
        double x = 0;
        for (size_t i = 0; i < m.rows(); ++i) {
            for (size_t j = 0; j < m.columns(); ++j) {
                x = std::max(x, std::fabs(m(i, j)));
            }
        }
        return x;
    }

    double max_abs(const std::vector<double>& v) {
        double x = 0;
        for (double e : v) {
            x = std::max(x, std::fabs(e));
        }
        return x;
    }

    // ‖got - want‖_max / ‖want‖_max
    double rel_diff(const vector<double>& got, const std::vector<double>& want) {
        double d = 0;
        for (size_t i = 0; i < want.size(); ++i) {
            d = std::max(d, std::fabs(got[i] - want[i]));
        }
        const double s = max_abs(want);
        return s > 0 ? d / s : d;
    }

    // ‖A x - b‖_∞ / (‖A‖_∞ ‖x‖_∞ + ‖b‖_∞): the normwise backward error
    double backward_error(const matrix& a, const vector<double>& x, const std::vector<double>& b) {
        double r = 0, an = 0, xn = 0, bn = 0;
        for (size_t i = 0; i < a.rows(); ++i) {
            long double s = 0;
            double row = 0;
            for (size_t j = 0; j < a.columns(); ++j) {
                s += (long double)a(i, j) * x[j];
                row += std::fabs(a(i, j));
            }
            r = std::max(r, double(std::fabs(s - b[i])));
            an = std::max(an, row);
            bn = std::max(bn, std::fabs(b[i]));
        }
        for (double e : x) {
            xn = std::max(xn, std::fabs(e));
        }
        return r / (an * xn + bn);
    }

    // ‖XᵀX - I‖_max for the columns of X
    double orthogonality(const matrix& x) {
        double d = 0;
        for (size_t i = 0; i < x.columns(); ++i) {
            for (size_t j = 0; j < x.columns(); ++j) {
                long double s = 0;
                for (size_t k = 0; k < x.rows(); ++k) {
                    s += (long double)x(k, i) * x(k, j);
                }
                d = std::max(d, double(std::fabs(s - (i == j ? 1.0L : 0.0L))));
            }
        }
        return d;
    }
}

// ---- the matrix

TEST(LinalgMatrix, ShapesAndElements) {
    matrix e;
    EXPECT_EQ(e.rows(), 0u);
    EXPECT_EQ(e.columns(), 0u);
    EXPECT_TRUE(e.empty());
    matrix z(2, 3);
    EXPECT_EQ(z.size(), 6u);
    EXPECT_EQ(z(1, 2), 0.0);
    matrix f(2, 2, -0.0);
    EXPECT_TRUE(std::signbit(f(1, 1)));
    matrix a = {{1, 2, 3}, {4, 5, 6}};
    EXPECT_EQ(a.rows(), 2u);
    EXPECT_EQ(a.columns(), 3u);
    EXPECT_EQ(a(1, 0), 4.0);
    a(1, 0) = 7;
    EXPECT_EQ(a.data()[3], 7.0);
    matrix wide(0, 5);
    EXPECT_EQ(wide.columns(), 5u);
    EXPECT_TRUE(wide.empty());
    EXPECT_THROW((matrix{{1, 2}, {3}}), std::invalid_argument);
    EXPECT_EQ(matrix::identity(3), (matrix{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}));
    EXPECT_EQ(matrix::identity(0).rows(), 0u);
    // past the address space: refused before anything is allocated
    EXPECT_THROW(matrix(size_t(1) << 32, size_t(1) << 32), std::length_error);
    EXPECT_THROW(matrix(SIZE_MAX / 8 + 1, 1), std::length_error);
}

TEST(LinalgMatrix, CopiesAreDeepAndViewsHoldTheBuffer) {
    matrix a = {{1, 2}, {3, 4}};
    matrix b = a;
    b(0, 0) = 9;
    EXPECT_EQ(a(0, 0), 1.0);
    mdslice<const double, 2> v;
    {
        matrix t = {{5, 6}, {7, 8}};
        v = t.view();
    }
    collector::force_collect(true);
    EXPECT_EQ(v(1, 0), 7.0);
    // a view of any strides copied
    matrix c(a.view().transposed());
    EXPECT_EQ(c, (matrix{{1, 3}, {2, 4}}));
    EXPECT_EQ(a.transposed(), c);
    matrix big = random_matrix(37, 70, 1);
    matrix bt = big.transposed();
    for (size_t i = 0; i < 37; ++i) {
        for (size_t j = 0; j < 70; ++j) {
            ASSERT_EQ(bt(j, i), big(i, j));
        }
    }
}

TEST(LinalgMatrix, Arithmetic) {
    matrix a = {{1, 2}, {3, 4}};
    matrix b = {{0.5, -1}, {2, 0}};
    EXPECT_EQ(a + b, (matrix{{1.5, 1}, {5, 4}}));
    EXPECT_EQ(a - b, (matrix{{0.5, 3}, {1, 4}}));
    EXPECT_EQ(-a, (matrix{{-1, -2}, {-3, -4}}));
    EXPECT_EQ(a * 2.0, (matrix{{2, 4}, {6, 8}}));
    EXPECT_EQ(2.0 * a, a * 2.0);
    EXPECT_EQ(a / 2.0, (matrix{{0.5, 1}, {1.5, 2}}));
    matrix c = a;
    c += b;
    c -= b;
    EXPECT_EQ(c, a);
    c *= 3;
    c /= 3;
    EXPECT_EQ(c, a);
    EXPECT_THROW(a + matrix(2, 3), std::invalid_argument);
    EXPECT_THROW(a - matrix(3, 2), std::invalid_argument);
    EXPECT_THROW(c += matrix(1, 1), std::invalid_argument);
    // NaN equal to nothing
    matrix n = {{std::nan("")}};
    EXPECT_FALSE(n == n);
    EXPECT_FALSE(matrix(2, 3) == matrix(3, 2));
    EXPECT_TRUE(matrix(0, 3) == matrix(0, 3));
    EXPECT_FALSE(matrix(0, 3) == matrix(3, 0));
    // views of strides of any choice add element by element
    matrix t = a.view().transposed() + a.view();
    EXPECT_EQ(t, (matrix{{2, 5}, {5, 8}}));
}

TEST(LinalgMatrix, TextRoundTrip) {
    matrix a = {{1, -2.5}, {1e-300, 3.141592653589793}};
    EXPECT_EQ(a.to_string(), "[[1, -2.5], [1e-300, 3.141592653589793]]");
    EXPECT_EQ(matrix::parse(a.to_string()).value(), a);
    EXPECT_EQ(matrix("[[1,2],[3,4]]"), (matrix{{1, 2}, {3, 4}}));
    EXPECT_EQ(matrix(" [ [ 1 , +2 ] ,\n [ 3e0 , -4 ] ] "), (matrix{{1, 2}, {3, -4}}));
    EXPECT_EQ(matrix("[]").rows(), 0u);
    auto one_empty = matrix("[[]]");
    EXPECT_EQ(one_empty.rows(), 1u);
    EXPECT_EQ(one_empty.columns(), 0u);
    EXPECT_EQ(matrix("[[], []]").rows(), 2u);
    matrix special("[[inf, -inf, nan]]");
    EXPECT_TRUE(std::isinf(special(0, 0)) && special(0, 0) > 0);
    EXPECT_TRUE(std::isinf(special(0, 1)) && special(0, 1) < 0);
    EXPECT_TRUE(std::isnan(special(0, 2)));
    EXPECT_EQ(special.to_string(), "[[inf, -inf, nan]]");
    EXPECT_EQ(matrix(0, 0).to_string(), "[]");
    EXPECT_EQ(matrix(1, 0).to_string(), "[[]]");
    // every double of a random matrix back exactly
    matrix r = random_matrix(5, 7, 2);
    EXPECT_EQ(matrix::parse(r.to_string()).value(), r);
}

TEST(LinalgMatrix, ParseErrors) {
    struct Case {
        const char* text;
        size_t offset;
    };
    const Case cases[] = {
        {"", 0},                  // empty
        {"   ", 0},               // empty
        {"1", 0},                 // no bracket
        {"[1]", 1},               // a row wanted
        {"[[1, 2]", 7},           // the closing bracket
        {"[[1, 2]] x", 9},        // trailing text
        {"[[1 2]]", 4},           // a comma wanted
        {"[[1, 2], [3]]", 9},     // ragged: at the row
        {"[[1, 2], [3, 4, 5]]", 9},
        {"[[1, x]]", 5},          // not a number
        {"[[1, 1e999]]", 5},      // out of range
        {"[[-1e-400]]", 2},       // below the least subnormal (the header's text, review L4)
        {"[[0x10]]", 3},          // hexadecimal: "0" reads, "x" is no comma
        {"[[--1]]", 2},
        {"[[1,]]", 4},
        {"[[1], 2]", 6},
    };
    for (const auto& c : cases) {
        auto r = matrix::parse(c.text);
        ASSERT_FALSE(r.has_value()) << c.text;
        EXPECT_EQ(r.error().offset(), c.offset) << c.text << ": " << r.error().message();
    }
    // what the header lists as read: '+', inf, infinity, nan, -nan
    const auto special = matrix::parse("[[+1, +inf, infinity, -inf, nan, -nan]]");
    ASSERT_TRUE(special.has_value());
    EXPECT_EQ((*special)(0, 0), 1.0);
    EXPECT_EQ((*special)(0, 1), HUGE_VAL);
    EXPECT_EQ((*special)(0, 2), HUGE_VAL);
    EXPECT_EQ((*special)(0, 3), -HUGE_VAL);
    EXPECT_TRUE(std::isnan((*special)(0, 4)) && !std::signbit((*special)(0, 4)));
    EXPECT_TRUE(std::isnan((*special)(0, 5)) && std::signbit((*special)(0, 5)));
    EXPECT_THROW(matrix("[[1"), bad_expected_access<math::parse_error>);
    EXPECT_NE(std::string(matrix::parse("[[1], [2, 3]]").error().message()).find("row"), std::string::npos);
}

// ---- products

TEST(LinalgProduct, AgainstNumpy) {
    for (const auto& t : linalg_vectors::products) {
        matrix a = make(t.m, t.k, t.a);
        matrix b = make(t.k, t.n, t.b);
        matrix c = a * b;
        ASSERT_EQ(c.rows(), t.m);
        ASSERT_EQ(c.columns(), t.n);
        // |c - c_ref| <= 2k ε Σ|a||b| per element (γ_k of Higham 3.5, with numpy's own error)
        for (size_t i = 0; i < t.m; ++i) {
            for (size_t j = 0; j < t.n; ++j) {
                double mag = 0;
                for (size_t p = 0; p < t.k; ++p) {
                    mag += std::fabs(a(i, p) * b(p, j));
                }
                EXPECT_LE(std::fabs(c(i, j) - t.c[i * t.n + j]), 2.0 * double(t.k + 1) * eps * mag) << t.name;
            }
        }
    }
}

TEST(LinalgProduct, LargeAndStridedAgainstLongDouble) {
    // across the kernel's tile edges (6 × 8), its panel depth (256), the row
    // blocks (96) and the parallel split (2^21 multiply-adds)
    struct Shape {
        size_t m, k, n;
    };
    for (Shape s : {Shape{97, 257, 33}, Shape{6, 8, 8}, Shape{7, 9, 9}, Shape{130, 129, 131}, Shape{193, 300, 61}, Shape{1, 500, 700}}) {
        matrix a = random_matrix(s.m, s.k, 3);
        matrix b = random_matrix(s.k, s.n, 4);
        matrix c = a * b;
        auto ref = naive(a, b);
        double worst = 0;
        for (size_t i = 0; i < s.m * s.n; ++i) {
            worst = std::max(worst, double(std::fabs(c.data()[i] - ref[i])));
        }
        // the entries are sums of k products of standard normals: |a||b| about k
        EXPECT_LE(worst, 4.0 * double(s.k) * eps * double(s.k)) << s.m << "x" << s.k << "x" << s.n;
        // the same bits every time, whatever the split over the workers
        matrix again = a * b;
        EXPECT_TRUE(std::equal(c.data(), c.data() + c.size(), again.data())) << s.m << "x" << s.k << "x" << s.n;
    }
}

TEST(LinalgProduct, ViewsGiveTheProductOfTheirCopies) {
    matrix big = random_matrix(150, 140, 5);
    auto block = big.view().sub(std::pair{10, 110}, std::pair{20, 120});
    auto t = block.transposed();
    matrix got = t * block;
    matrix want = matrix(t) * matrix(block);
    auto ref = naive(matrix(t), matrix(block));
    for (size_t i = 0; i < got.size(); ++i) {
        ASSERT_LE(std::fabs(got.data()[i] - double(ref[i])), 1e-12 * 100) << i;
        ASSERT_LE(std::fabs(want.data()[i] - double(ref[i])), 1e-12 * 100) << i;
    }
    // a matrix times a vector, of every layout
    auto x = random_vector(100, 6);
    vector<double> xs(x.begin(), x.end());
    for (const auto& v : {block, block.transposed()}) {
        vector<double> y = v * span<const double>(xs);
        matrix vc(v);
        for (size_t i = 0; i < vc.rows(); ++i) {
            long double s = 0;
            for (size_t j = 0; j < vc.columns(); ++j) {
                s += (long double)vc(i, j) * x[j];
            }
            EXPECT_LE(std::fabs(y[i] - double(s)), 1e-13 * 100);
        }
    }
    matrix strided = make(3, 3, {1, 2, 3, 4, 5, 6, 7, 8, 9});
    auto every_other = mdslice<const double, 2>(strided.view().elements(), {2, 2}, {6, 2});   // (0,0) (0,2) (2,0) (2,2)
    vector<double> y = every_other * vector<double>{1, 1};
    EXPECT_EQ(y[0], 4.0);
    EXPECT_EQ(y[1], 16.0);
}

TEST(LinalgProduct, Boundaries) {
    matrix a(3, 0);
    matrix b(0, 4);
    matrix c = a * b;   // k = 0: zeros
    EXPECT_EQ(c, matrix(3, 4));
    EXPECT_EQ((matrix(0, 3) * matrix(3, 2)).rows(), 0u);
    EXPECT_EQ((matrix(2, 3) * matrix(3, 0)).columns(), 0u);
    EXPECT_THROW(matrix(2, 3) * matrix(2, 3), std::invalid_argument);
    EXPECT_THROW((matrix(2, 3) * vector<double>{1, 2}), std::invalid_argument);
    EXPECT_EQ((matrix(2, 0) * vector<double>{}).size(), 2u);
    EXPECT_EQ((matrix{{2}} * matrix{{3}})(0, 0), 6.0);
    // NaN and infinity go through as the products give them
    matrix n = {{std::nan(""), 1}, {1, 1}};
    matrix p = n * matrix::identity(2);
    EXPECT_TRUE(std::isnan(p(0, 0)));
    EXPECT_EQ(p(1, 1), 1.0);
    try {
        matrix(2, 3) * matrix(4, 5);
        FAIL();
    } catch (const std::invalid_argument& e) {
        EXPECT_NE(std::string(e.what()).find("2x3"), std::string::npos);
        EXPECT_NE(std::string(e.what()).find("4x5"), std::string::npos);
    }
}

// An operand with a zero extent has no elements, and their address may be
// null (an empty matrix's buffer, an empty view's slice): nothing steps from
// it by a stride (DESIGN 943). Under the undefined-behaviour sanitizer each
// test below stopped the old code at the site it names ("applying non-zero
// offset to null pointer"; the stage close's run of 2026-11-01 met the first);
// the results are those an empty sum and an empty copy give
namespace {
    // views over no elements, strides apart: m.view().elements() of a 0 × 0
    // matrix is an empty slice, its address null
    mdslice<const double, 2> empty_view(size_t rows, size_t columns, ptrdiff_t rs, ptrdiff_t cs) {
        return mdslice<const double, 2>(matrix().view().elements(), {rows, columns}, {rs, cs});
    }
}

TEST(LinalgEmpty, MatrixOfNoColumnsTimesAVector) {
    // each row a dot product of no terms: 0 (linalg.cpp:354)
    EXPECT_EQ(matrix(3, 0) * vector<double>{}, (vector<double>{0, 0, 0}));
    EXPECT_EQ(empty_view(3, 0, 5, 1) * vector<double>{}, (vector<double>{0, 0, 0}));
}

TEST(LinalgEmpty, ViewOfNoRowsTimesAVector) {
    // no rows, columns apart: the column path (linalg.cpp:359)
    EXPECT_EQ((empty_view(0, 3, 1, 5) * vector<double>{1, 2, 3}).size(), 0u);
}

TEST(LinalgEmpty, CopyOfAStridedViewOfNoColumns) {
    // linalg.cpp:43
    auto v = empty_view(3, 0, 5, 2);
    ASSERT_FALSE(v.contiguous());
    matrix c(v);
    EXPECT_EQ(c.rows(), 3u);
    EXPECT_EQ(c.columns(), 0u);
    EXPECT_EQ(c, matrix(3, 0));
}

TEST(LinalgEmpty, FrobeniusNormOfAStridedViewOfNoColumns) {
    // row by row (linalg.cpp:424); the other kinds 0 as well
    auto v = empty_view(3, 0, 5, 2);
    EXPECT_EQ(math::norm(v), 0.0);
    EXPECT_EQ(math::norm(v, math::matrix_norm::one), 0.0);
    EXPECT_EQ(math::norm(v, math::matrix_norm::infinity), 0.0);
    EXPECT_EQ(math::norm(v, math::matrix_norm::spectral), 0.0);
}

TEST(LinalgEmpty, PivotedQrOfNoRows) {
    // the norms of the columns (linalg_lu.cpp:422)
    for (bool pivoting : {false, true}) {
        math::qr f(matrix(0, 3), pivoting);
        EXPECT_EQ(f.rows(), 0u);
        EXPECT_EQ(f.columns(), 3u);
        EXPECT_EQ(f.rank(), 0u);
        EXPECT_EQ(f.permutation(), (vector<size_t>{0, 1, 2}));
        EXPECT_EQ(f.q(), matrix(0, 0));
        EXPECT_EQ(f.r(), matrix(0, 3));
        EXPECT_THROW(f.solve(vector<double>{}), std::invalid_argument);
        math::qr g(empty_view(0, 3, 2, 5), pivoting);
        EXPECT_EQ(g.rank(), 0u);
        EXPECT_EQ(g.permutation(), (vector<size_t>{0, 1, 2}));
    }
}

TEST(LinalgEmpty, OneLineFormsOfStridedEmptyViews) {
    // the same shapes through the products, the sum and the one-line forms
    // (least_squares copies the view: linalg.cpp:43 under the old code)
    auto no_columns = empty_view(3, 0, 5, 2);
    auto no_rows = empty_view(0, 3, 1, 5);
    EXPECT_EQ(no_columns * matrix(0, 2), matrix(3, 2));
    EXPECT_EQ(no_columns + matrix(3, 0), matrix(3, 0));
    EXPECT_EQ(-no_columns, matrix(3, 0));
    EXPECT_EQ(math::rank(no_columns).value(), 0u);
    EXPECT_EQ(math::least_squares(no_columns, vector<double>{1, 2, 3}).value().size(), 0u);
    EXPECT_EQ(math::least_squares(no_rows, vector<double>{}).value(), (vector<double>{0, 0, 0}));
    math::svd s(no_rows);
    EXPECT_TRUE(s.ok());
    EXPECT_EQ(s.singular_values().size(), 0u);
    EXPECT_EQ(s.v(), matrix(3, 0));
}

// A strided view's Frobenius norm is NaN when an element is NaN, as the
// contiguous one is (docs/sgcl/math/norm.md): the rows' norms combined by
// hypot gave infinity for a NaN in one row and an infinity in a later one,
// since hypot(NaN, ∞) is ∞ (C, F.10.4.3)
TEST(LinalgMatrix, StridedFrobeniusNormOfNaNAndInfinityIsNaN) {
    matrix a = {{std::nan(""), HUGE_VAL}, {0, 0}};
    auto t = a.view().transposed();   // rows (NaN, 0) and (∞, 0)
    ASSERT_FALSE(t.contiguous());
    EXPECT_TRUE(std::isnan(math::norm(a)));
    EXPECT_TRUE(std::isnan(math::norm(t)));
    EXPECT_TRUE(std::isnan(math::norm(matrix(t))));
    // an infinity without a NaN stays infinity on both paths
    matrix b = {{1, HUGE_VAL}, {0, 0}};
    EXPECT_TRUE(std::isinf(math::norm(b.view().transposed())));
    EXPECT_TRUE(std::isinf(math::norm(b)));
}

TEST(LinalgVector, DotAndNorm) {
    EXPECT_EQ(math::dot(vector<double>{1, 2, 3}, vector<double>{4, 5, 6}), 32.0);
    EXPECT_EQ(math::dot(vector<double>{}, vector<double>{}), 0.0);
    EXPECT_THROW(math::dot(vector<double>{1}, vector<double>{1, 2}), std::invalid_argument);
    auto a = random_vector(1001, 7);
    auto b = random_vector(1001, 8);
    long double s = 0, mag = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        s += (long double)a[i] * b[i];
        mag += std::fabs((long double)a[i] * b[i]);
    }
    EXPECT_LE(std::fabs(math::dot(a, b) - double(s)), 1002 * eps * double(mag));
    EXPECT_EQ(math::norm(vector<double>{3, 4}), 5.0);
    EXPECT_EQ(math::norm(vector<double>{}), 0.0);
    // scaled: no overflow at 1e300, no underflow at 1e-300
    EXPECT_NEAR(math::norm(vector<double>{3e300, 4e300}) / 5e300, 1.0, 4 * eps);
    EXPECT_NEAR(math::norm(vector<double>{3e-300, 4e-300}) / 5e-300, 1.0, 4 * eps);
    EXPECT_NEAR(math::norm(vector<double>{3e-320, 4e-320}) / 5e-320, 1.0, 1e-3);   // subnormal: their own precision
    EXPECT_TRUE(std::isnan(math::norm(vector<double>{1, std::nan("")})));
    EXPECT_TRUE(std::isinf(math::norm(vector<double>{1, -HUGE_VAL})));
}

TEST(LinalgMatrix, NormsAgainstNumpy) {
    for (const auto& t : linalg_vectors::squares) {
        matrix a = make(t.n, t.n, t.a);
        EXPECT_NEAR(math::norm(a) / t.fro, 1.0, 4 * eps * t.n) << t.name;
        EXPECT_NEAR(math::norm(a, math::matrix_norm::one) / t.one, 1.0, 2 * eps * t.n) << t.name;
        EXPECT_NEAR(math::norm(a, math::matrix_norm::infinity) / t.inf, 1.0, 2 * eps * t.n) << t.name;
        EXPECT_NEAR(math::norm(a, math::matrix_norm::spectral) / t.two, 1.0, 16 * eps * t.n) << t.name;
        // a transposed view swaps 1 and ∞
        EXPECT_NEAR(math::norm(a.view().transposed(), math::matrix_norm::one) / t.inf, 1.0, 2 * eps * t.n) << t.name;
        EXPECT_NEAR(math::norm(a.view().transposed()) / t.fro, 1.0, 4 * eps * t.n) << t.name;
    }
    EXPECT_EQ(math::norm(matrix(0, 3)), 0.0);
    EXPECT_EQ(math::norm(matrix(0, 3), math::matrix_norm::spectral), 0.0);
    EXPECT_TRUE(std::isnan(math::norm(matrix{{std::nan(""), 0}}, math::matrix_norm::one)));
    EXPECT_THROW(math::norm(matrix(1, 1), math::matrix_norm(9)), std::invalid_argument);
}

// ---- LU

TEST(LinalgLu, AgainstNumpy) {
    for (const auto& t : linalg_vectors::squares) {
        const size_t n = t.n;
        matrix a = make(n, n, t.a);
        math::lu f(a);
        ASSERT_FALSE(f.singular()) << t.name;
        // x within c·n·ε / rcond of numpy's (both backward stable)
        const double bound = 10.0 * double(n) * eps / t.rcond;
        auto x = f.solve(t.b).value();
        EXPECT_LE(rel_diff(x, t.x), bound) << t.name;
        EXPECT_LE(backward_error(a, x, t.b), 4.0 * double(n) * eps) << t.name;
        if (std::isfinite(t.det) && std::fabs(t.det) >= std::numeric_limits<double>::min()) {
            EXPECT_NEAR(f.determinant() / t.det, 1.0, bound) << t.name;
        } else {
            EXPECT_EQ(f.determinant(), t.det) << t.name;   // (1e±150)^4 past the doubles: ∞ or 0, as numpy's
        }
        auto inv = f.inverse().value();
        double d = 0;
        for (size_t i = 0; i < n * n; ++i) {
            d = std::max(d, std::fabs(inv.data()[i] - t.inverse[i]));
        }
        EXPECT_LE(d / max_abs(t.inverse), bound) << t.name;
        // the estimate bounds the true 1/cond₁ from above, within the factor of 3 Higham reports
        const double rc = f.rcond();
        EXPECT_GE(rc, t.rcond * (1 - 1e-10)) << t.name;
        EXPECT_LE(rc, 3.0 * t.rcond) << t.name;
        EXPECT_LE(rc, 3.0 * t.rcond_lapack) << t.name;
        // PA = LU
        const matrix& lu = f.factors();
        const auto& piv = f.pivots();
        double back = 0;
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                long double s = 0;
                for (size_t k = 0; k <= std::min(i, j); ++k) {
                    s += (long double)(k == i ? 1.0 : lu(i, k)) * lu(k, j);
                }
                back = std::max(back, double(std::fabs(s - a(piv[i], j))));
            }
        }
        EXPECT_LE(back / max_abs(a), 4.0 * double(n) * eps) << t.name;
        // many right-hand sides at once: the same as one at a time
        auto x2 = f.solve(make(n, 1, t.b)).value();
        EXPECT_LE(rel_diff(vector<double>(x2.data(), x2.data() + n), t.x), bound) << t.name;
    }
}

TEST(LinalgLu, IllConditionedAgainstMpmath) {
    for (const auto& t : linalg_vectors::ills) {
        matrix a = make(t.n, t.n, t.a);
        math::lu f(a);
        auto x = f.solve(t.b).value();
        // forward error <= c·n·ε·cond₁ (Higham 9.2; the exact solution of the rounded system from mpmath)
        EXPECT_LE(rel_diff(x, t.x), 4.0 * double(t.n) * eps * t.cond1) << t.name;
        EXPECT_NEAR(f.determinant() / t.det, 1.0, std::max(1e-13, 4.0 * double(t.n) * eps * t.cond1)) << t.name;
        // rcond against the true 1 / cond₁: from above, within a factor of 10
        EXPECT_GE(f.rcond(), (1.0 / t.cond1) * 0.5) << t.name;
        EXPECT_LE(f.rcond(), 10.0 / t.cond1) << t.name;
    }
}

TEST(LinalgLu, LargeBlocked) {
    // blocked steps of 64 columns and the trailing products: residuals
    for (size_t n : {63u, 64u, 65u, 129u, 300u}) {
        matrix a = random_matrix(n, n, uint32_t(n));
        auto b = random_vector(n, uint32_t(n + 1));
        math::lu f(a);
        auto x = f.solve(b).value();
        EXPECT_LE(backward_error(a, x, b), 8.0 * double(n) * eps) << n;
        auto inv = f.inverse().value();
        matrix i = a * inv;
        double d = 0;
        for (size_t r = 0; r < n; ++r) {
            for (size_t c = 0; c < n; ++c) {
                d = std::max(d, std::fabs(i(r, c) - (r == c ? 1.0 : 0.0)));
            }
        }
        EXPECT_LE(d, 10.0 * double(n) * eps / f.rcond()) << n;
    }
}

TEST(LinalgLu, Boundaries) {
    EXPECT_THROW(math::lu(matrix(2, 3)), std::invalid_argument);
    math::lu e(matrix(0, 0));
    EXPECT_EQ(e.size(), 0u);
    EXPECT_FALSE(e.singular());
    EXPECT_EQ(e.determinant(), 1.0);   // the empty product
    EXPECT_EQ(e.solve(vector<double>{}).value().size(), 0u);
    EXPECT_EQ(e.inverse().value().rows(), 0u);
    EXPECT_TRUE(std::isinf(e.rcond()));
    math::lu one(matrix{{-4}});
    EXPECT_EQ(one.determinant(), -4.0);
    EXPECT_EQ(one.solve(vector<double>{2}).value()[0], -0.5);
    EXPECT_EQ(one.rcond(), 1.0);
    // singular: factored, then refused
    math::lu s(matrix{{1, 2}, {2, 4}});
    EXPECT_TRUE(s.singular());
    EXPECT_EQ(s.determinant(), 0.0);
    EXPECT_EQ(s.rcond(), 0.0);
    EXPECT_FALSE(s.solve(vector<double>{1, 2}).has_value());
    EXPECT_FALSE(s.solve(matrix(2, 1)).has_value());
    EXPECT_FALSE(s.inverse().has_value());
    EXPECT_EQ(s.solve(vector<double>{1, 2}).error().code(), math::errc::singular);
    EXPECT_NE(std::string(s.solve(vector<double>{1, 2}).error().message().as_string_view()).find("singular"), std::string::npos);
    math::lu zero(matrix(3, 3));
    EXPECT_TRUE(zero.singular());
    EXPECT_THROW(s.solve(vector<double>{1}), std::invalid_argument);
    EXPECT_THROW(s.solve(matrix(3, 1)), std::invalid_argument);
    // near-singular: factors, with a tiny rcond
    math::lu near(matrix{{1, 1}, {1, 1 + 1e-15}});
    EXPECT_FALSE(near.singular());
    EXPECT_LT(near.rcond(), 1e-14);
    // NaN: a NaN result, no loop
    math::lu nan(matrix{{std::nan(""), 1}, {1, 1}});
    auto x = nan.solve(vector<double>{1, 1});
    ASSERT_TRUE(x.has_value());
    EXPECT_TRUE(std::isnan(x.value()[0]) || std::isnan(x.value()[1]));
    EXPECT_TRUE(std::isnan(nan.rcond()));
    // the pivots: row i of PA is row pivots()[i] of A
    math::lu p(matrix{{0, 1}, {1, 0}});
    EXPECT_EQ(p.pivots()[0], 1u);
    EXPECT_EQ(p.pivots()[1], 0u);
    EXPECT_EQ(p.determinant(), -1.0);
    // a handle: copies share the factorization
    math::lu q = p;
    EXPECT_EQ(&q.factors(), &p.factors());
}

TEST(LinalgLu, WorkGrowsAsTheCube) {
    // n and 2n below the parallel split: 8 times the work, not more
    matrix a = random_matrix(60, 60, 9);
    matrix b = random_matrix(120, 120, 10);
    auto c = linearity::compare([&] { return math::lu(a).factors().size(); }, [&] { return math::lu(b).factors().size(); }, 10.0);
    EXPECT_TRUE(c.within) << c.describe();
}

// ---- Cholesky

TEST(LinalgCholesky, AgainstNumpy) {
    for (const auto& t : linalg_vectors::spds) {
        matrix a = make(t.n, t.n, t.a);
        math::cholesky f(a);
        EXPECT_EQ(f.ok(), t.ok) << t.name;
        if (!t.ok) {
            EXPECT_FALSE(f.solve(t.b).has_value()) << t.name;
            EXPECT_TRUE(std::isnan(f.determinant())) << t.name;
            continue;
        }
        const double n = double(t.n);
        double d = 0;
        for (size_t i = 0; i < t.n * t.n; ++i) {
            d = std::max(d, std::fabs(f.l().data()[i] - t.l[i]));
        }
        EXPECT_LE(d / max_abs(t.l), 8.0 * n * eps) << t.name;
        auto x = f.solve(t.b).value();
        EXPECT_LE(rel_diff(x, t.x), 16.0 * n * eps * n) << t.name;   // these are well conditioned (B Bᵀ + n I)
        EXPECT_NEAR(f.determinant() / t.det, 1.0, 32.0 * n * eps) << t.name;   // a product of 2n factors, each within a few ε
        auto xs = f.solve(make(t.n, 1, t.b)).value();
        EXPECT_LE(rel_diff(vector<double>(xs.data(), xs.data() + t.n), t.x), 16.0 * n * eps * n) << t.name;
    }
}

TEST(LinalgCholesky, LowerTriangleOnlyAndBlocked) {
    for (size_t n : {5u, 64u, 65u, 200u}) {
        matrix g = random_matrix(n, n, uint32_t(20 + n));
        matrix a = g * g.transposed();
        for (size_t i = 0; i < n; ++i) {
            a(i, i) += double(n);
        }
        matrix junk = a;
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                junk(i, j) = std::nan("");
            }
        }
        math::cholesky f(junk);
        ASSERT_TRUE(f.ok()) << n;
        // L Lᵀ = A, zeros above the diagonal
        const matrix& l = f.l();
        matrix llt = l * l.transposed();
        double d = 0;
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                d = std::max(d, std::fabs(llt(i, j) - a(i, j)));
                if (j > i) {
                    ASSERT_EQ(l(i, j), 0.0);
                }
            }
        }
        EXPECT_LE(d / max_abs(a), 4.0 * double(n) * eps) << n;
        auto b = random_vector(n, uint32_t(n));
        auto x = f.solve(b).value();
        EXPECT_LE(backward_error(a, x, b), 8.0 * double(n) * eps) << n;
    }
}

TEST(LinalgCholesky, Boundaries) {
    EXPECT_THROW(math::cholesky(matrix(2, 1)), std::invalid_argument);
    math::cholesky e(matrix(0, 0));
    EXPECT_TRUE(e.ok());
    EXPECT_EQ(e.size(), 0u);
    EXPECT_EQ(e.determinant(), 1.0);
    math::cholesky z(matrix{{0}});
    EXPECT_FALSE(z.ok());
    math::cholesky n(matrix{{std::nan("")}});
    EXPECT_FALSE(n.ok());
    math::cholesky inf(matrix{{HUGE_VAL}});
    EXPECT_TRUE(inf.ok());   // ∞ is above zero: the factor is ∞, as LAPACK's
    // a failed pivot: l() holds the columns before it
    math::cholesky f(matrix{{4, 0, 0}, {2, -1, 0}, {1, 1, 1}});
    EXPECT_FALSE(f.ok());
    EXPECT_EQ(f.l()(0, 0), 2.0);
    EXPECT_EQ(f.l()(1, 0), 1.0);
    EXPECT_EQ(f.l()(1, 1), 0.0);
    EXPECT_THROW(f.solve(vector<double>{1, 2}), std::invalid_argument);
    EXPECT_FALSE(f.solve(matrix(3, 2)).has_value());
}

TEST(LinalgCholesky, FailedPivotKeepsTheColumnsBefore) {
    // n·I + ones with pivot 70 made negative: the columns before it are those
    // of the positive definite matrix (pivot 70 restored), the rows below the
    // failing block included (review M7: they held the partly updated A)
    const size_t n = 200;
    matrix good(n, n);
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < n; ++j) {
            good(i, j) = i == j ? double(n) : 1.0;
        }
    }
    matrix bad = good;
    bad(70, 70) = -5;
    math::cholesky f(bad), g(good);
    ASSERT_FALSE(f.ok());
    ASSERT_TRUE(g.ok());
    double diff = 0;
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < 70; ++j) {
            diff = std::max(diff, std::fabs(f.l()(i, j) - g.l()(i, j)));
        }
        for (size_t j = 70; j < n; ++j) {
            ASSERT_EQ(f.l()(i, j), 0.0) << i << " " << j;
        }
    }
    EXPECT_LE(diff, 4 * eps);
}

// ---- QR, SVD and least squares

TEST(LinalgQr, AgainstScipy) {
    for (const auto& t : linalg_vectors::rects) {
        if (t.m == 0 || t.n == 0) {
            continue;
        }
        matrix a = make(t.m, t.n, t.a);
        const size_t k = std::min(t.m, t.n);
        const double scale = std::max(1.0, t.two);
        for (bool pivoting : {false, true}) {
            math::qr f(a, pivoting);
            matrix q = f.q();
            matrix r = f.r();
            ASSERT_EQ(q.rows(), t.m);
            ASSERT_EQ(q.columns(), k);
            ASSERT_EQ(r.rows(), k);
            ASSERT_EQ(r.columns(), t.n);
            EXPECT_LE(orthogonality(q), 4.0 * double(t.m) * eps) << t.name;
            // A P = Q R, R upper triangular
            matrix qrm = q * r;
            const auto& p = f.permutation();
            double d = 0;
            for (size_t i = 0; i < t.m; ++i) {
                for (size_t j = 0; j < t.n; ++j) {
                    d = std::max(d, std::fabs(qrm(i, j) - a(i, p[j])));
                    if (i < k && j < i) {
                        ASSERT_EQ(r(i, j), 0.0);
                    }
                }
            }
            EXPECT_LE(d, 8.0 * double(t.m) * eps * scale) << t.name;
            if (pivoting) {
                // |diag R| as LAPACK's dgeqp3 (its pivots the same, the norms being distinct here)
                for (size_t i = 0; i < k; ++i) {
                    EXPECT_NEAR(std::fabs(r(i, i)), t.rdiag[i], 8.0 * double(t.m) * eps * scale) << t.name << " " << i;
                    if (t.rdiag[i] > 1e-8 * scale) {
                        EXPECT_EQ(p[i], t.perm[i]) << t.name << " " << i;
                    }
                }
                EXPECT_EQ(f.rank(), t.rank) << t.name;
            }
            if (t.m >= t.n) {
                auto x = f.solve(t.b);
                if (t.rank == t.n) {
                    ASSERT_TRUE(x.has_value()) << t.name;
                    EXPECT_LE(rel_diff(x.value(), t.x), 1e-10) << t.name;
                } else if (!pivoting) {
                    EXPECT_FALSE(x.has_value()) << t.name;
                } else {
                    // the basic solution: the least residual too
                    double norm_b = 0;
                    for (double v : t.b) {
                        norm_b += v * v;
                    }
                    norm_b = std::sqrt(norm_b);
                    auto res = [&](const auto& v) {
                        double s = 0;
                        for (size_t i = 0; i < t.m; ++i) {
                            long double e = -t.b[i];
                            for (size_t j = 0; j < t.n; ++j) {
                                e += (long double)a(i, j) * v[j];
                            }
                            s += double(e * e);
                        }
                        return std::sqrt(s);
                    };
                    // within the perturbation bound of a least-squares residual: c·m·ε·(σ₁ / σ_r)·‖b‖
                    const double cond = t.sigma[0] / t.sigma[t.rank - 1];
                    EXPECT_NEAR(res(x.value()), res(t.x), 16.0 * double(t.m) * eps * cond * norm_b) << t.name;
                }
            } else {
                EXPECT_THROW(f.solve(t.b), std::invalid_argument) << t.name;
            }
        }
    }
}

TEST(LinalgSvd, AgainstNumpy) {
    for (const auto& t : linalg_vectors::rects) {
        matrix a = make(t.m, t.n, t.a);
        const size_t k = std::min(t.m, t.n);
        for (bool full : {false, true}) {
            math::svd s(a, full);
            ASSERT_TRUE(s.ok()) << t.name;
            const auto& sv = s.singular_values();
            ASSERT_EQ(sv.size(), k) << t.name;
            const double s1 = k ? t.sigma[0] : 0.0;
            for (size_t i = 0; i < k; ++i) {
                EXPECT_LE(std::fabs(sv[i] - t.sigma[i]), 8.0 * double(std::max(t.m, t.n)) * eps * s1) << t.name << " " << i;
                if (i) {
                    EXPECT_LE(sv[i], sv[i - 1]);
                }
                EXPECT_GE(sv[i], 0.0);
            }
            const matrix& u = s.u();
            const matrix& v = s.v();
            ASSERT_EQ(u.rows(), t.m);
            ASSERT_EQ(u.columns(), full ? t.m : k);
            ASSERT_EQ(v.rows(), t.n);
            ASSERT_EQ(v.columns(), full ? t.n : k);
            EXPECT_LE(orthogonality(u), 8.0 * double(t.m + 1) * eps) << t.name;
            EXPECT_LE(orthogonality(v), 8.0 * double(t.n + 1) * eps) << t.name;
            // A = U Σ Vᵀ
            double d = 0;
            for (size_t i = 0; i < t.m; ++i) {
                for (size_t j = 0; j < t.n; ++j) {
                    long double x = 0;
                    for (size_t l = 0; l < k; ++l) {
                        x += (long double)u(i, l) * sv[l] * v(j, l);
                    }
                    d = std::max(d, double(std::fabs(x - a(i, j))));
                }
            }
            EXPECT_LE(d, 8.0 * double(std::max(t.m, t.n)) * eps * std::max(s1, 1e-300)) << t.name;
            EXPECT_EQ(s.rank(), t.rank) << t.name;
        }
        math::svd s(a);
        auto pinv = s.pinv().value();
        ASSERT_EQ(pinv.rows(), t.n);
        ASSERT_EQ(pinv.columns(), t.m);
        double d = 0;
        for (size_t i = 0; i < t.n * t.m; ++i) {
            d = std::max(d, std::fabs(pinv.data()[i] - t.pinv[i]));
        }
        // the pseudo-inverse's error grows with σ₁ / σ_r
        const double cond = t.rank ? t.sigma[0] / t.sigma[t.rank - 1] : 1.0;
        EXPECT_LE(d, 64.0 * double(std::max(t.m, t.n)) * eps * cond * std::max(1.0, max_abs(t.pinv))) << t.name;
        auto x = s.solve(t.b).value();
        EXPECT_LE(rel_diff(x, t.x), 64.0 * double(std::max(t.m, t.n)) * eps * cond) << t.name;
        // the one-line forms
        auto ls = math::least_squares(a, t.b).value();
        EXPECT_LE(rel_diff(ls, t.x), 64.0 * double(std::max(t.m, t.n)) * eps * cond) << t.name;
        EXPECT_EQ(math::rank(a).value(), t.rank) << t.name;
        if (t.m && t.n) {
            EXPECT_NEAR(math::norm(a, math::matrix_norm::spectral), t.two, 8.0 * double(std::max(t.m, t.n)) * eps * t.two) << t.name;
        }
    }
}

TEST(LinalgSvd, LargerAndBoundaries) {
    for (auto [m, n] : {std::pair<size_t, size_t>{120, 80}, {80, 120}, {200, 3}, {1, 1}}) {
        matrix a = random_matrix(m, n, uint32_t(m * 7 + n));
        math::svd s(a);
        ASSERT_TRUE(s.ok());
        EXPECT_LE(orthogonality(s.u()), 8.0 * double(m) * eps);
        EXPECT_LE(orthogonality(s.v()), 8.0 * double(n) * eps);
        matrix us = s.u();
        for (size_t i = 0; i < us.rows(); ++i) {
            for (size_t j = 0; j < us.columns(); ++j) {
                us(i, j) *= s.singular_values()[j];
            }
        }
        matrix back = us * s.v().transposed();
        double d = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            d = std::max(d, std::fabs(back.data()[i] - a.data()[i]));
        }
        EXPECT_LE(d, 16.0 * double(std::max(m, n)) * eps * s.singular_values()[0]) << m << "x" << n;
    }
    math::svd e(matrix(0, 0));
    EXPECT_TRUE(e.ok());
    EXPECT_EQ(e.singular_values().size(), 0u);
    EXPECT_EQ(e.rank(), 0u);
    math::svd e2(matrix(3, 0));
    EXPECT_EQ(e2.u().rows(), 3u);
    EXPECT_EQ(e2.u().columns(), 0u);
    EXPECT_EQ(e2.solve(vector<double>{1, 2, 3}).value().size(), 0u);
    math::svd e3(matrix(3, 0), true);
    EXPECT_EQ(e3.u(), matrix::identity(3));
    math::svd n(matrix{{1, std::nan("")}, {0, 1}});
    EXPECT_FALSE(n.ok());
    EXPECT_FALSE(n.pinv().has_value());
    EXPECT_FALSE(n.solve(vector<double>{1, 1}).has_value());
    EXPECT_EQ(n.rank(), 0u);
    math::svd inf(matrix{{HUGE_VAL, 0}, {0, 1}});
    EXPECT_FALSE(inf.ok());
    EXPECT_THROW(math::svd(matrix(2, 2)).solve(vector<double>{1}), std::invalid_argument);
    // the rank tolerance: given, or max(m, n)·ε·σ₁
    math::svd g(matrix{{1, 0}, {0, 1e-17}});
    EXPECT_EQ(g.rank(), 1u);
    EXPECT_EQ(g.rank(0), 2u);
    EXPECT_EQ(g.rank(2), 0u);
    EXPECT_EQ(math::rank(matrix{{1, 0}, {0, 1e-17}}, 0).value(), 2u);
    EXPECT_EQ(math::rank(matrix(0, 4)).value(), 0u);
    // values far from 1 scaled, nothing overflows
    math::svd big(matrix{{1e300, 1e300}, {0, 1e300}});
    ASSERT_TRUE(big.ok());
    EXPECT_NEAR(big.singular_values()[0] / (1e300 * 1.6180339887498949), 1.0, 1e-15);
    math::svd tiny(matrix{{1e-300, 1e-300}, {0, 1e-300}});
    EXPECT_NEAR(tiny.singular_values()[1] / (1e-300 * 0.6180339887498949), 1.0, 1e-15);
}

// A = [[1, 2], [3, 4]]·scale with every entry subnormal (and one row of
// normal doubles for the scale 1e-300): numpy's values over the scale. The
// reflections' reciprocals of subnormal columns overflowed (review C4)
TEST(LinalgQr, SubnormalColumns) {
    for (double scale : {1e-300, 1e-310, 1e-315}) {
        const matrix a = matrix{{1, 2}, {3, 4}}.view() * scale;
        math::qr q(a);
        const matrix& r = q.r();
        // numpy: R = [[-3.16227766, -4.42718872], [0, -0.632455532]]·scale
        const double tol = 1e-8;   // the subnormals' own precision at 1e-315 (17 bits fewer)
        EXPECT_NEAR(std::fabs(r(0, 0)) / scale, 3.1622776601683795, tol) << scale;
        EXPECT_NEAR(std::fabs(r(0, 1)) / scale, 4.427188724235731, tol) << scale;
        EXPECT_NEAR(std::fabs(r(1, 1)) / scale, 0.6324555320336759, tol) << scale;
        EXPECT_EQ(r(1, 0), 0.0);
        for (size_t i = 0; i < 2; ++i) {
            for (size_t j = 0; j < 2; ++j) {
                EXPECT_TRUE(std::isfinite(q.q()(i, j))) << scale;
            }
        }
    }
}

TEST(LinalgSvd, SubnormalMatrix) {
    for (double scale : {1e-310, 1e-315}) {
        const matrix a = matrix{{1, 2}, {3, 4}}.view() * scale;
        math::svd s(a);
        ASSERT_TRUE(s.ok()) << scale;
        // numpy: 5.464985704219043, 0.3659661906262578 (times the scale)
        EXPECT_NEAR(s.singular_values()[0] / scale, 5.464985704219043, 1e-8) << scale;
        EXPECT_NEAR(s.singular_values()[1] / scale, 0.3659661906262578, 1e-8) << scale;
        EXPECT_EQ(s.rank(), 2u);
        math::eigen_symmetric es(matrix{{1, 2}, {2, 4}}.view() * scale);
        ASSERT_TRUE(es.ok()) << scale;
        EXPECT_NEAR(es.values()[1] / scale, 5.0, 1e-8) << scale;
        EXPECT_NEAR(es.values()[0] / scale, 0.0, 1e-8) << scale;
    }
}

TEST(LinalgSvd, RankAndSpectralNormOfNaNAndInfinity) {
    // review L6: rank() of a NaN matrix was 0 without a signal and the
    // spectral norm of an infinite one NaN where the other kinds give ∞
    const double nan = std::nan("");
    const matrix with_nan = {{1, 2}, {nan, 4}}, with_inf = {{1, 2}, {HUGE_VAL, 4}};
    EXPECT_FALSE(math::rank(with_nan).has_value());
    EXPECT_FALSE(math::rank(with_inf).has_value());
    math::svd s(with_nan);
    EXPECT_FALSE(s.ok());
    EXPECT_EQ(s.rank(), 0u);   // the documented rule: 0 when not ok()
    for (auto kind : {math::matrix_norm::frobenius, math::matrix_norm::one, math::matrix_norm::infinity, math::matrix_norm::spectral}) {
        EXPECT_TRUE(std::isnan(math::norm(with_nan, kind))) << int(kind);
        EXPECT_EQ(math::norm(with_inf, kind), HUGE_VAL) << int(kind);
    }
    // both: NaN wins
    EXPECT_TRUE(std::isnan(math::norm(matrix{{nan, HUGE_VAL}}, math::matrix_norm::spectral)));
    EXPECT_EQ(math::rank(matrix{{1, 2}, {2, 4}}).value(), 1u);
}

TEST(LinalgSolve, LeastSquaresOfSubnormalMatrix) {
    for (double scale : {1e-310, 1e-315}) {
        const matrix a = matrix{{1, 2}, {3, 4}}.view() * scale;
        auto x = math::least_squares(a, vector<double>{scale, scale});
        ASSERT_TRUE(x.has_value()) << scale;
        // numpy: (-1, 1); the entries' own precision is 4.9e-324 / scale
        // (2.5e-9 at 1e-315), times κ(A) ≈ 15
        const double tol = 64 * 15 * std::numeric_limits<double>::denorm_min() / scale + 16 * eps;
        EXPECT_NEAR((*x)[0], -1.0, tol) << scale;
        EXPECT_NEAR((*x)[1], 1.0, tol) << scale;
    }
}

// ---- eigenproblems

TEST(LinalgEigenSymmetric, AgainstNumpy) {
    for (const auto& t : linalg_vectors::symmetrics) {
        matrix a = make(t.n, t.n, t.a);
        // the upper triangle never read
        matrix junk = a;
        for (size_t i = 0; i < t.n; ++i) {
            for (size_t j = i + 1; j < t.n; ++j) {
                junk(i, j) = std::nan("");
            }
        }
        math::eigen_symmetric e(junk);
        ASSERT_TRUE(e.ok()) << t.name;
        double anorm = 0;
        for (double v : t.values) {
            anorm = std::max(anorm, std::fabs(v));
        }
        const double bound = 8.0 * double(t.n) * eps * anorm;
        for (size_t i = 0; i < t.n; ++i) {
            EXPECT_NEAR(e.values()[i], t.values[i], bound) << t.name << " " << i;
        }
        const matrix& v = e.vectors();
        EXPECT_LE(orthogonality(v), 8.0 * double(t.n) * eps) << t.name;
        // A v = λ v
        matrix av = a * v;
        double r = 0;
        for (size_t i = 0; i < t.n; ++i) {
            for (size_t j = 0; j < t.n; ++j) {
                r = std::max(r, std::fabs(av(i, j) - e.values()[j] * v(i, j)));
            }
        }
        EXPECT_LE(r, bound) << t.name;
        math::eigen_symmetric only(a, false);
        EXPECT_EQ(only.vectors().rows(), 0u);
        for (size_t i = 0; i < t.n; ++i) {
            EXPECT_NEAR(only.values()[i], t.values[i], bound) << t.name;
        }
    }
}

TEST(LinalgEigenSymmetric, LargerAndBoundaries) {
    const size_t n = 150;
    matrix g = random_matrix(n, n, 31);
    matrix a = g + g.transposed();
    math::eigen_symmetric e(a);
    ASSERT_TRUE(e.ok());
    EXPECT_LE(orthogonality(e.vectors()), 8.0 * double(n) * eps);
    matrix av = a * e.vectors();
    double r = 0, anorm = std::max(std::fabs(e.values()[0]), std::fabs(e.values()[n - 1]));
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < n; ++j) {
            r = std::max(r, std::fabs(av(i, j) - e.values()[j] * e.vectors()(i, j)));
        }
        if (i) {
            EXPECT_LE(e.values()[i - 1], e.values()[i]);
        }
    }
    EXPECT_LE(r, 8.0 * double(n) * eps * anorm);
    EXPECT_THROW(math::eigen_symmetric(matrix(2, 3)), std::invalid_argument);
    math::eigen_symmetric empty(matrix(0, 0));
    EXPECT_TRUE(empty.ok());
    EXPECT_EQ(empty.values().size(), 0u);
    math::eigen_symmetric one(matrix{{-3}});
    EXPECT_EQ(one.values()[0], -3.0);
    EXPECT_EQ(one.vectors()(0, 0) * one.vectors()(0, 0), 1.0);
    math::eigen_symmetric nan(matrix{{1, 0}, {std::nan(""), 1}});
    EXPECT_FALSE(nan.ok());
    EXPECT_TRUE(std::isnan(nan.values()[0]));
    math::eigen_symmetric inf(matrix{{HUGE_VAL, 0}, {0, 1}});
    EXPECT_FALSE(inf.ok());
}

namespace {
    void check_general(const matrix& a, const math::eigen& e, double residual_bound, const char* name) {
        const size_t n = a.rows();
        auto v = e.vectors();
        for (size_t j = 0; j < n; ++j) {
            double nn = 0, big = 0;
            cd largest;
            double r = 0;
            for (size_t i = 0; i < n; ++i) {
                cd av = 0;
                for (size_t k = 0; k < n; ++k) {
                    av += a(i, k) * v(k, j);
                }
                r = std::max(r, std::abs(av - e.values()[j] * v(i, j)));
                nn += std::norm(v(i, j));
                if (std::abs(v(i, j)) > big) {
                    big = std::abs(v(i, j));
                    largest = v(i, j);
                }
            }
            EXPECT_NEAR(nn, 1.0, 8 * double(n) * eps) << name << " " << j;
            EXPECT_EQ(largest.imag(), 0.0) << name << " " << j;
            EXPECT_LE(r, residual_bound) << name << " " << j;
        }
    }
}

TEST(LinalgEigen, AgainstNumpy) {
    for (const auto& t : linalg_vectors::generals) {
        matrix a = make(t.n, t.n, t.a);
        math::eigen e(a);
        ASSERT_TRUE(e.ok()) << t.name;
        std::vector<cd> got(e.values().begin(), e.values().end());
        std::sort(got.begin(), got.end(), [](cd x, cd y) {
            const double rx = std::round(x.real() * 1e9), ry = std::round(y.real() * 1e9);
            return rx != ry ? rx < ry : x.imag() < y.imag();
        });
        const double scale = std::max(1.0, math::norm(a));
        for (size_t i = 0; i < t.n; ++i) {
            EXPECT_LE(std::abs(got[i] - cd(t.re[i], t.im[i])), t.tolerance * scale) << t.name << " " << i;
        }
        // pairs: conjugates next to each other, the positive imaginary part first
        for (size_t i = 0; i < t.n; ++i) {
            if (e.values()[i].imag() > 0) {
                ASSERT_LT(i + 1, t.n);
                EXPECT_EQ(e.values()[i + 1], std::conj(e.values()[i])) << t.name;
            }
        }
        if (std::string(t.name) != "jordan3") {   // defective: its vectors nearly parallel, the residual still small
            check_general(a, e, 16.0 * double(t.n) * eps * scale * 1e3, t.name);
        }
        math::eigen only(a, false);
        EXPECT_EQ(only.vectors().extent(0), 0u);
        for (size_t i = 0; i < t.n; ++i) {
            EXPECT_EQ(only.values()[i], e.values()[i]) << t.name;   // the same iteration, without the vectors' rows
        }
    }
}

TEST(LinalgEigen, LargerAndBoundaries) {
    const size_t n = 100;
    matrix a = random_matrix(n, n, 41);
    math::eigen e(a);
    ASSERT_TRUE(e.ok());
    check_general(a, e, 64.0 * double(n) * eps * math::norm(a), "random100");
    // the sum of the eigenvalues is the trace, their product the determinant
    cd sum = 0;
    double trace = 0;
    for (size_t i = 0; i < n; ++i) {
        sum += e.values()[i];
        trace += a(i, i);
    }
    EXPECT_NEAR(sum.real(), trace, 1e-10 * double(n));
    EXPECT_NEAR(sum.imag(), 0.0, 1e-10 * double(n));
    EXPECT_THROW(math::eigen(matrix(1, 2)), std::invalid_argument);
    math::eigen empty(matrix(0, 0));
    EXPECT_TRUE(empty.ok());
    EXPECT_EQ(empty.vectors().extent(0), 0u);
    math::eigen one(matrix{{5}});
    EXPECT_EQ(one.values()[0], cd(5, 0));
    EXPECT_EQ(one.vectors()(0, 0), cd(1, 0));
    math::eigen rot(matrix{{0, -1}, {1, 0}});
    EXPECT_NEAR(rot.values()[0].imag(), 1.0, 4 * eps);
    EXPECT_NEAR(rot.values()[0].real(), 0.0, 4 * eps);
    math::eigen nan(matrix{{1, std::nan("")}, {0, 1}});
    EXPECT_FALSE(nan.ok());
    EXPECT_TRUE(std::isnan(nan.values()[0].real()));
    EXPECT_TRUE(std::isnan(nan.vectors()(0, 0).real()));
    // zero matrix and a matrix of one repeated eigenvalue: deflate at once
    math::eigen zero(matrix(4, 4));
    ASSERT_TRUE(zero.ok());
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(zero.values()[i], cd(0, 0));
    }
    // values far from 1: scaled, nothing overflows
    math::eigen big(matrix{{1e300, 2e300}, {-2e300, 1e300}});
    ASSERT_TRUE(big.ok());
    EXPECT_NEAR(big.values()[0].real() / 1e300, 1.0, 1e-14);
    EXPECT_NEAR(std::fabs(big.values()[0].imag()) / 2e300, 1.0, 1e-14);
}

TEST(LinalgEigen, ScaledToSubnormalsAndBadlyBalanced) {
    // the largest entry subnormal: its scaling had no finite reciprocal
    // (review C3: ok() with inf values); numpy 5.372281323269e-310,
    // -3.7228132326903e-311; within 4ε‖A‖ plus the subnormals' spacing
    const matrix a = matrix{{1, 2}, {3, 4}}.view() * 1e-310;
    math::eigen e(a);
    ASSERT_TRUE(e.ok());
    std::vector<double> re = {e.values()[0].real(), e.values()[1].real()};
    std::sort(re.begin(), re.end());
    const double tol = 4 * eps * math::norm(a) + 4 * std::numeric_limits<double>::denorm_min();
    EXPECT_NEAR(re[0], -3.7228132326903e-311, tol);
    EXPECT_NEAR(re[1], 5.372281323269e-310, tol);
    EXPECT_EQ(e.values()[0].imag(), 0.0);
    // entry ratios past 2^2048: the balancing's factor left the doubles
    // (values NaN with ok()); true values 1 ± 1e-6 (numpy prints 1, 1)
    for (const matrix& m : {matrix{{1, 1e308}, {1e-320, 1}}, matrix{{1, 1e-320}, {1e308, 1}}}) {
        math::eigen f(m);
        ASSERT_TRUE(f.ok());
        std::vector<double> v = {f.values()[0].real(), f.values()[1].real()};
        std::sort(v.begin(), v.end());
        // λ = 1 ± √(bc), bc = 1e308·1e-320 ≈ 1e-12 (1e-320 a subnormal)
        const double off = std::sqrt(m(0, 1) * m(1, 0));
        EXPECT_NEAR(v[0], 1 - off, 1e-15);
        EXPECT_NEAR(v[1], 1 + off, 1e-15);
        // the vectors finite and unit
        for (size_t j = 0; j < 2; ++j) {
            const double norm = std::hypot(std::abs(f.vectors()(0, j)), std::abs(f.vectors()(1, j)));
            EXPECT_NEAR(norm, 1.0, 1e-14);
        }
    }
    // a graded 3 × 3 past the same range: upper triangular to working precision
    math::eigen g(matrix{{1, 1e308, 0}, {1e-320, 2, 1e308}, {0, 1e-320, 3}});
    ASSERT_TRUE(g.ok());
    for (const cd& v : g.values()) {
        EXPECT_TRUE(std::isfinite(v.real()) && std::isfinite(v.imag()));
    }
}

TEST(LinalgEigen, NearlyScalarMatrices) {
    // base·I + eps·R: the shift's column from sums and products cancelled to
    // noise there, every run ended at the step cap (review M1); mpmath's
    // values at 40 digits, each matched to the nearest unused one, within
    // 1e-14·‖A‖ (numpy's own are off by up to 1.7e-14 at base 5)
    for (const auto& t : linalg_vectors::nearly_scalars) {
        matrix a(t.n, t.n);
        std::uint64_t x = t.seed;
        for (size_t i = 0; i < t.n; ++i) {
            for (size_t j = 0; j < t.n; ++j) {
                x = 6364136223846793005ull * x + 1442695040888963407ull;
                const double r = double(x >> 11) * 0x1p-52 - 1.0;
                a(i, j) = (i == j ? t.base : 0.0) + t.eps * r;
            }
        }
        math::eigen e(a, false);
        ASSERT_TRUE(e.ok()) << t.base << " " << t.eps << " " << t.n;
        std::vector<cd> got(e.values().begin(), e.values().end());
        std::vector<bool> used(t.n, false);
        for (size_t i = 0; i < t.n; ++i) {
            const cd want(t.re[i], t.im[i]);
            size_t best = t.n;
            for (size_t k = 0; k < t.n; ++k) {
                if (!used[k] && (best == t.n || std::abs(got[k] - want) < std::abs(got[best] - want))) {
                    best = k;
                }
            }
            used[best] = true;
            EXPECT_LE(std::abs(got[best] - want), 1e-14 * std::max(1.0, t.base)) << t.base << " " << t.eps << " " << t.n << " " << i;
        }
    }
}

TEST(LinalgEigen, WorkGrowsAsTheCube) {
    matrix a = random_matrix(40, 40, 51);
    matrix b = random_matrix(80, 80, 52);
    auto c = linearity::compare([&] { return math::eigen(a).values().size(); }, [&] { return math::eigen(b).values().size(); }, 11.0);
    EXPECT_TRUE(c.within) << c.describe();
    auto s = linearity::compare([&] { return math::svd(a).singular_values().size(); }, [&] { return math::svd(b).singular_values().size(); }, 11.0);
    EXPECT_TRUE(s.within) << s.describe();
    auto h = linearity::compare([&] { return math::eigen_symmetric(a).values().size(); },
                                [&] { return math::eigen_symmetric(b).values().size(); }, 11.0);
    EXPECT_TRUE(h.within) << h.describe();
}

// ---- the one-line forms

TEST(LinalgOneLine, Forms) {
    matrix a = {{2, 1}, {1, 3}};
    auto x = math::solve(a, vector<double>{4, 7}).value();
    EXPECT_NEAR(x[0], 1.0, 4 * eps);
    EXPECT_NEAR(x[1], 2.0, 4 * eps);
    EXPECT_NEAR(math::determinant(a), 5.0, 8 * eps);
    auto inv = math::inverse(a).value();
    EXPECT_NEAR(inv(0, 0), 0.6, 4 * eps);
    EXPECT_NEAR(inv(0, 1), -0.2, 4 * eps);
    EXPECT_FALSE(math::solve(matrix{{1, 2}, {2, 4}}, vector<double>{1, 1}).has_value());
    EXPECT_FALSE(math::inverse(matrix{{0}}).has_value());
    EXPECT_EQ(math::determinant(matrix{{0}}), 0.0);
    EXPECT_THROW(math::solve(matrix(2, 3), vector<double>{1, 2}), std::invalid_argument);
    EXPECT_THROW(math::solve(a, vector<double>{1}), std::invalid_argument);
    EXPECT_THROW(math::least_squares(a, vector<double>{1}), std::invalid_argument);
    EXPECT_THROW(math::determinant(matrix(2, 3)), std::invalid_argument);
    EXPECT_EQ(math::rank(a).value(), 2u);
    // least squares of a line through three points: y = 1 + x (by hand)
    matrix design = {{1, 0}, {1, 1}, {1, 2}};
    auto line = math::least_squares(design, vector<double>{1, 2, 3}).value();
    EXPECT_NEAR(line[0], 1.0, 8 * eps);
    EXPECT_NEAR(line[1], 1.0, 8 * eps);
    // underdetermined: the minimum-norm solution of x + y = 2 is (1, 1)
    auto mn = math::least_squares(matrix{{1, 1}}, vector<double>{2}).value();
    EXPECT_NEAR(mn[0], 1.0, 8 * eps);
    EXPECT_NEAR(mn[1], 1.0, 8 * eps);
    // rank-deficient tall: the minimum-norm solution as well, x = y
    auto rd = math::least_squares(matrix{{1, 1}, {1, 1}, {1, 1}}, vector<double>{2, 2, 2}).value();
    EXPECT_NEAR(rd[0], 1.0, 8 * eps);
    EXPECT_NEAR(rd[1], 1.0, 8 * eps);
}
