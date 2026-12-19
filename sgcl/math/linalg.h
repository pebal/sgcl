//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/aliases.h>
#include <sgcl/math/error.h>
#include <sgcl/math/family.h>
#include <sgcl/math/matrix.h>

#include <cassert>
#include <cstddef>
#include <cstdint>

// Dense linear algebra of doubles (DESIGN 627): a matrix, the products of
// matrices and vectors, and the factorizations a program solves systems,
// least-squares problems and eigenproblems with — LU with partial pivoting,
// Cholesky, Householder QR (with column pivoting on request), the singular
// value decomposition and the eigenproblems of symmetric and of general
// matrices — each made once and then used for many right-hand sides.
//
// Every function takes its matrices as mdslice<const double, 2>: a matrix
// converts, and so does any 2-D view with strides (a transposed() view, a
// sub() block, the pixels of an image), nothing copied. Vectors are
// span<const double> (a vector<double> and any contiguous array convert) and results are
// vector<double>. Shapes that do not fit together are the program's
// mistake (std::invalid_argument naming the shapes, checked once per
// call); what the numbers decide — a singular matrix, one that is not
// positive definite, an iteration that does not converge — is an expected
// with a math::error (error.h: a code and a sentence), or ok() false. NaN or infinity in the input gives NaN in
// the result or an error, never an endless loop: every iteration is bounded.
namespace sgcl::inline v1::math::detail {
    struct LuState;              // src/math/linalg_state.h (the library's alone)
    struct CholeskyState;
    struct QrState;
    struct SvdState;
    struct EigenSymmetricState;
    struct EigenState;
}

namespace sgcl::inline v1::math {

    // The sum of the products of the elements (the sizes equal)
    SGCL_API double dot(span<const double> a, span<const double> b);

    // The 2-norm, scaled: no overflow or underflow on the way
    SGCL_API double norm(span<const double> x) noexcept;

    enum class matrix_norm : uint8_t {
        frobenius,   // the square root of the sum of the squares
        one,         // the largest sum of a column's absolute values
        infinity,    // the largest sum of a row's absolute values
        spectral     // the largest singular value (an SVD)
    };

    // Every kind: NaN when A holds a NaN, else infinity when it holds an
    // infinity (the spectral one too: its SVD is not ok() then)

    SGCL_API double norm(const mdslice<const double, 2>& a, matrix_norm kind = matrix_norm::frobenius);

    // PA = LU with partial pivoting, blocked (right-looking, the trailing
    // updates by the product's kernel). A singular matrix factors: solve
    // and inverse then refuse it
    class lu {
    public:
        using families = sgcl::families<family::factorization>;

        // A square matrix (invalid_argument otherwise)
        SGCL_API explicit lu(const mdslice<const double, 2>& a);

        SGCL_API size_t size() const noexcept;

        // A pivot exactly zero
        SGCL_API bool singular() const noexcept;

        // x of A x = b (b.size() == size()); singular: an error
        SGCL_API expected<vector<double>, error> solve(span<const double> b) const;

        // X of A X = B, every column of B a right-hand side
        SGCL_API expected<matrix, error> solve(const mdslice<const double, 2>& b) const;

        // The product of the pivots with the permutation's sign (0 when
        // singular; it may overflow to infinity as the product does)
        SGCL_API double determinant() const noexcept;

        SGCL_API expected<matrix, error> inverse() const;

        // An estimate of 1 / (‖A‖₁ ‖A⁻¹‖₁) (Hager's method in Higham's form:
        // a few solves with A and Aᵀ): near 1 well conditioned, near the
        // machine epsilon (2.2e-16) or below singular to working precision;
        // 0 when singular
        SGCL_API double rcond() const;

        // L below the diagonal (its unit diagonal not stored) and U on and
        // above it, in one matrix of the rows of PA
        SGCL_API const matrix& factors() const noexcept;

        // Row i of PA is row pivots()[i] of A
        SGCL_API const vector<size_t>& pivots() const noexcept;

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT lu(sgcl::detail::FromWord, const tracked_ptr<detail::LuState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LuState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LuState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LuState> _s;
    };

    // A = L Lᵀ of a symmetric positive definite matrix, blocked. The lower
    // triangle is read, the upper one never
    class cholesky {
    public:
        using families = sgcl::families<family::factorization>;

        SGCL_API explicit cholesky(const mdslice<const double, 2>& a);

        SGCL_API size_t size() const noexcept;

        // Positive definite: every pivot above zero (false for NaN)
        SGCL_API bool ok() const noexcept;

        SGCL_API expected<vector<double>, error> solve(span<const double> b) const;

        SGCL_API expected<matrix, error> solve(const mdslice<const double, 2>& b) const;

        // The product of the squared diagonal of L; NaN when not ok()
        SGCL_API double determinant() const noexcept;

        // L (zeros above the diagonal); when not ok(), the columns before
        // the failed pivot
        SGCL_API const matrix& l() const noexcept;

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT cholesky(sgcl::detail::FromWord, const tracked_ptr<detail::CholeskyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::CholeskyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::CholeskyState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::CholeskyState> _s;
    };

    // A P = Q R by Householder reflections, P the identity or, with
    // pivoting, the column order that puts the largest remaining column
    // first at each step (Businger and Golub): |R(i, i)| then falls, and
    // the rank shows on the diagonal
    class qr {
    public:
        using families = sgcl::families<family::factorization>;

        SGCL_API explicit qr(const mdslice<const double, 2>& a, bool pivoting = false);

        SGCL_API size_t rows() const noexcept;

        SGCL_API size_t columns() const noexcept;

        // Q of the thin form: rows() × min(rows, columns), orthonormal columns
        SGCL_API matrix q() const;

        // R: min(rows, columns) × columns, upper triangular
        SGCL_API matrix r() const;

        // Column i of A P is column permutation()[i] of A (0, 1, ... without pivoting)
        SGCL_API const vector<size_t>& permutation() const noexcept;

        // The number of |R(i, i)| above tol; a negative tol is
        // max(rows, columns) · ε · |R(0, 0)|. Without pivoting the count of
        // the diagonal, which reveals the rank only with pivoting
        SGCL_API size_t rank(double tol = -1) const noexcept;

        // The least-squares solution of A x ≈ b (rows() ≥ columns(), b of
        // rows() values). Rank-deficient: without pivoting an error, with
        // it the basic solution (zeros at the columns past the rank)
        SGCL_API expected<vector<double>, error> solve(span<const double> b) const;

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT qr(sgcl::detail::FromWord, const tracked_ptr<detail::QrState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::QrState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::QrState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::QrState> _s;
    };

    // A = U Σ Vᵀ: Householder bidiagonalization (Golub and Kahan), then the
    // implicit-shift QR iteration on the bidiagonal. Thin by default (U of
    // m × k, V of n × k, k = min(m, n)); full: U m × m, V n × n
    class svd {
    public:
        using families = sgcl::families<family::factorization>;

        SGCL_API explicit svd(const mdslice<const double, 2>& a, bool full = false);

        // Converged within 30·k sweeps (false for NaN or infinity)
        SGCL_API bool ok() const noexcept;

        // Descending, k of them
        SGCL_API const vector<double>& singular_values() const noexcept;

        SGCL_API const matrix& u() const noexcept;

        SGCL_API const matrix& v() const noexcept;

        // The number of singular values above tol; a negative tol is
        // max(m, n) · ε · σ₁; 0 when not ok() (check ok() first: NaN or an
        // infinity in A, or no convergence)
        SGCL_API size_t rank(double tol = -1) const noexcept;

        // The pseudo-inverse (n × m), the singular values at or below the
        // rank tolerance treated as zero. Not ok(): errc::not_finite for a
        // NaN or an infinity in A, else errc::no_convergence (solve too)
        SGCL_API expected<matrix, error> pinv(double tol = -1) const;

        // The minimum-norm least-squares solution of A x ≈ b (b of m values)
        SGCL_API expected<vector<double>, error> solve(span<const double> b, double tol = -1) const;

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT svd(sgcl::detail::FromWord, const tracked_ptr<detail::SvdState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SvdState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SvdState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::SvdState> _s;
    };

    // The eigenvalues and eigenvectors of a symmetric matrix: Householder
    // tridiagonalization, then implicit QR steps with Wilkinson's shift
    // (a bulge chased by plane rotations). The lower triangle is read
    class eigen_symmetric {
    public:
        using families = sgcl::families<family::eigen_decomposition>;

        SGCL_API explicit eigen_symmetric(const mdslice<const double, 2>& a, bool vectors = true);

        // Converged within 30·n sweeps (false for NaN or infinity)
        SGCL_API bool ok() const noexcept;

        // Ascending
        SGCL_API const vector<double>& values() const noexcept;

        // Column j the unit eigenvector of values()[j] (orthonormal); 0 × 0
        // when made without vectors
        SGCL_API const matrix& vectors() const noexcept;

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT eigen_symmetric(sgcl::detail::FromWord, const tracked_ptr<detail::EigenSymmetricState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::EigenSymmetricState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::EigenSymmetricState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::EigenSymmetricState> _s;
    };

    // The eigenvalues and eigenvectors of a general square matrix:
    // balancing, Hessenberg reduction, Francis's double-shift QR iteration,
    // then the vectors by back substitution on the Schur form
    class eigen {
    public:
        using families = sgcl::families<family::eigen_decomposition>;

        SGCL_API explicit eigen(const mdslice<const double, 2>& a, bool vectors = true);

        // Converged within 30·n sweeps (false for NaN or infinity)
        SGCL_API bool ok() const noexcept;

        // In the order the Schur form gives them; a complex pair next to
        // each other, the one with the positive imaginary part first
        SGCL_API const vector<complex<double>>& values() const noexcept;

        // n × n, column j the eigenvector of values()[j], of unit 2-norm;
        // empty when made without vectors. A defective matrix has columns
        // that are (nearly) parallel
        SGCL_API mdslice<const complex<double>, 2> vectors() const noexcept;

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT eigen(sgcl::detail::FromWord, const tracked_ptr<detail::EigenState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::EigenState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::EigenState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::EigenState> _s;
    };

    // x of A x = b, A square (LU)
    SGCL_API expected<vector<double>, error> solve(const mdslice<const double, 2>& a, span<const double> b);

    // The least-squares x of A x ≈ b of any shape: QR with pivoting, the
    // minimum-norm solution of an SVD when A is rank-deficient
    SGCL_API expected<vector<double>, error> least_squares(const mdslice<const double, 2>& a, span<const double> b);

    SGCL_API expected<matrix, error> inverse(const mdslice<const double, 2>& a);

    SGCL_API double determinant(const mdslice<const double, 2>& a);

    // By an SVD; a negative tol is max(m, n) · ε · σ₁. An SVD not ok() is
    // an error, not a rank: errc::not_finite for a NaN or an infinity in A,
    // else errc::no_convergence
    SGCL_API expected<size_t, error> rank(const mdslice<const double, 2>& a, double tol = -1);
}


// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::lu) == 8);
    static_assert(alignof(sgcl::math::lu) == 8);
    static_assert(sizeof(sgcl::math::cholesky) == 8);
    static_assert(alignof(sgcl::math::cholesky) == 8);
    static_assert(sizeof(sgcl::math::qr) == 8);
    static_assert(alignof(sgcl::math::qr) == 8);
    static_assert(sizeof(sgcl::math::svd) == 8);
    static_assert(alignof(sgcl::math::svd) == 8);
    static_assert(sizeof(sgcl::math::eigen_symmetric) == 8);
    static_assert(alignof(sgcl::math::eigen_symmetric) == 8);
    static_assert(sizeof(sgcl::math::eigen) == 8);
    static_assert(alignof(sgcl::math::eigen) == 8);
}
#endif
// ABI layout end
