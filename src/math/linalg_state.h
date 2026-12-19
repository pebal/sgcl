//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/math/linalg.h, which the programs see declared only (DESIGN 571
// point 2), and the kernels the factorizations share (linalg_kernels.cpp)

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/matrix.h>
#include <sgcl/math/parse_error.h>

#include <complex>
#include <cstddef>
#include <limits>

namespace sgcl::inline v1::math::detail {
    constexpr double LinalgEps = std::numeric_limits<double>::epsilon();
    constexpr double LinalgNaN = std::numeric_limits<double>::quiet_NaN();

    // The matrix's private parts, for the library's functions
    struct MatrixAccess {
        // rows × columns, uninitialized past what vector<double>(n) zeroes;
        // length_error when the bytes do not fit in size_t
        static matrix make(size_t rows, size_t columns);

        static vector<double>& elements(matrix& m) noexcept {
            return m._elements;
        }

        // matrix::parse over the text's characters alone, read where they
        // lie: the fuzz harness hands it a buffer of exactly the input's
        // size (tests/fuzz/input.h, DESIGN 943)
        static expected<matrix, parse_error> parse(string_view text) noexcept;
    };

    // C = alpha · A · B (+ C when accumulate): A m × k and B k × n with any
    // strides (in elements), C row-major with row stride ldc. Packed panels,
    // the register-blocked kernel; split over the scheduler's workers when
    // parallel and m·n·k is large. The order of every sum is the same
    // whatever the split
    void gemm(size_t m, size_t n, size_t k, double alpha, const double* a, ptrdiff_t a_rs, ptrdiff_t a_cs, const double* b,
              ptrdiff_t b_rs, ptrdiff_t b_cs, double* c, ptrdiff_t ldc, bool accumulate, bool parallel = true);

    // The sum of a[i]·b[i] of n contiguous values (NEON: four FMA chains)
    double dot(const double* a, const double* b, size_t n) noexcept;

    // y[i] += s · x[i]
    void axpy(double* y, const double* x, double s, size_t n) noexcept;

    // The 2-norm of n values `stride` apart, scaled (no overflow or underflow)
    double norm2(const double* x, size_t n, ptrdiff_t stride) noexcept;

    // X = L⁻¹ X, L unit lower triangular n × n (row stride ldl, its diagonal
    // not read), X n × r (row stride ldx): blocked, the off-diagonal blocks
    // by gemm
    void trsm_lower_unit(size_t n, size_t r, const double* l, ptrdiff_t ldl, double* x, ptrdiff_t ldx);

    // X = L⁻¹ X, L lower triangular with its diagonal
    void trsm_lower(size_t n, size_t r, const double* l, ptrdiff_t ldl, double* x, ptrdiff_t ldx);

    // X = U⁻¹ X, U upper triangular with its diagonal
    void trsm_upper(size_t n, size_t r, const double* u, ptrdiff_t ldu, double* x, ptrdiff_t ldx);

    // X = L⁻ᵀ X: Lᵀ upper, read from L's lower triangle
    void trsm_lower_transposed(size_t n, size_t r, const double* l, ptrdiff_t ldl, double* x, ptrdiff_t ldx);

    // A Householder reflection H = I - tau v vᵀ (v[0] = 1) with H x = (beta,
    // 0, ...): x of n values `stride` apart; on return x[0] = beta and the
    // rest holds v[1..]. tau 0 when x[1..] is zero (H = I)
    double householder(double* x, size_t n, ptrdiff_t stride, double& beta) noexcept;

    // H applied from the left to rows [0, rows) of a block (row stride ld,
    // `cols` columns from c): v of `rows` values (v[0] = 1), `stride` apart
    // (the first one not read); w scratch of cols
    void reflect_rows(double* c, ptrdiff_t ld, size_t rows, size_t cols, const double* v, ptrdiff_t stride, double tau, double* w) noexcept;

    // H applied from the right to `rows` rows of a block: each row's
    // `cols` values from c (v of cols values, contiguous, v[0] = 1)
    void reflect_columns(double* c, ptrdiff_t ld, size_t rows, size_t cols, const double* v, double tau) noexcept;

    // Throws invalid_argument naming the operation and the shapes
    [[noreturn]] void throw_shape(const char* what, size_t r1, size_t c1, size_t r2, size_t c2);

    [[noreturn]] void throw_not_square(const char* what, size_t r, size_t c);

    // x (n × n, row-major) transposed in place
    void transpose_square(double* x, size_t n) noexcept;

    // A view as a row-major matrix: a copy
    matrix copy_of(const mdslice<const double, 2>& a);

    // Every element finite
    bool all_finite(const double* x, size_t n) noexcept;

    // Every element of the view finite (a failure path's question: why an
    // SVD is not ok)
    bool all_finite(const mdslice<const double, 2>& a) noexcept;

    struct LuState {
        matrix f;                  // L and U
        vector<size_t> swaps;      // row i swapped with swaps[i] at step i
        vector<size_t> pivots;     // the permutation
        double norm1 = 0;          // ‖A‖₁, for rcond
        bool singular = false;
        bool odd = false;          // an odd number of swaps
    };

    struct CholeskyState {
        matrix l;
        bool ok = false;
    };

    struct QrState {
        matrix f;                  // R on and above the diagonal, the reflectors' v below it
        vector<double> tau;
        vector<size_t> permutation;
        size_t m = 0, n = 0;
        bool pivoting = false;
    };

    struct SvdState {
        vector<double> sigma;
        matrix u, v;
        size_t m = 0, n = 0;
        bool ok = false;
        bool not_finite = false;   // not ok because the matrix held a NaN or an infinity; else the iteration's cap
    };

    struct EigenSymmetricState {
        vector<double> values;
        matrix vectors;
        bool ok = false;
    };

    struct EigenState {
        vector<std::complex<double>> values;
        vector<std::complex<double>> vectors;   // n × n row-major
        size_t n = 0;
        bool ok = false;
    };

    // The eigenvalues (ascending) and, when z is given, Zᵀ's rows rotated
    // along: implicit QR steps with Wilkinson's shift on the tridiagonal (d of
    // n, e of n - 1 in e[0 .. n - 2]); zt n × n row-major, row j the vector of
    // d[j]. False when 30·n steps did not converge or a value is not finite
    bool tridiagonal_qr(double* d, double* e, size_t n, double* zt) noexcept;

    // The SVD of a bidiagonal (d of n, e of n - 1): the singular values,
    // descending and non-negative, into d; ut (rows of Uᵀ, nu of them used,
    // each `ucols` long) and vt (n rows of Vᵀ, each `vcols` long) rotated
    // along (null: not kept). False when it did not converge
    bool bidiagonal_svd(double* d, double* e, size_t n, double* ut, size_t ucols, double* vt, size_t vcols) noexcept;
}
