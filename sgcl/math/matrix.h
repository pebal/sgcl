//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/parse_error.h>

#include <cassert>
#include <cstddef>
#include <initializer_list>

// math::matrix and the operators of matrices and of views of doubles (core's
// mdslice), in a header of their own (DESIGN 1015): every header of the
// library that hands a program a view of doubles includes it (linalg.h,
// optimize.h's jacobian, hypothesis.h), so no unit holds such a view
// without its operators. The factorizations and the solvers are linalg.h.
namespace sgcl::inline v1::math {
    class matrix;
}

namespace sgcl::inline v1::math::detail {
    struct MatrixAccess;         // src/math/linalg_state.h (the library's alone)

    // The arithmetic of matrices and views, the bodies of the operators:
    // matrix's own (hidden friends) and those of the views (core's mdslice
    // through sgcl::detail::MdsliceArithmetic<double>, below) call these
    SGCL_API matrix multiply(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b);

    SGCL_API vector<double> multiply(const mdslice<const double, 2>& a, span<const double> x);

    SGCL_API matrix multiply(const mdslice<const double, 2>& a, double s);

    SGCL_API matrix multiply(double s, const mdslice<const double, 2>& a);

    SGCL_API matrix divide(const mdslice<const double, 2>& a, double s);

    SGCL_API matrix add(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b);

    SGCL_API matrix subtract(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b);

    SGCL_API matrix negate(const mdslice<const double, 2>& a);
}

namespace sgcl::inline v1::math {
    // A dense matrix of doubles, row-major, that owns its elements: a value
    // whose copies are deep, as a vector's. Its layout is fixed: the
    // elements (a vector<double> of rows × columns), the rows, the columns
    class matrix {
    public:
        // 0 × 0
        matrix() noexcept = default;

        // rows × columns, every element `fill`; length_error when rows ×
        // columns × 8 bytes does not fit in size_t
        SGCL_API matrix(size_t rows, size_t columns, double fill = 0.0);

        // Its rows, {{1, 2}, {3, 4}}; rows of different lengths are
        // invalid_argument
        SGCL_API matrix(std::initializer_list<std::initializer_list<double>> rows);

        // A copy of the elements of a view
        SGCL_API explicit matrix(const mdslice<const double, 2>& m);

        // The matrix a literal of the program writes: parse's value, or
        // bad_expected_access<parse_error> with parse's message
        SGCL_API explicit matrix(string_view text);

        // A null pointer is no matrix (a string_view would take it in
        // C++20, DESIGN 962)
        matrix(std::nullptr_t) = delete;

        // n × n, ones on the diagonal
        SGCL_API static matrix identity(size_t n);

        // A matrix from its text as to_string writes it: rows in brackets
        // inside brackets, "[[1, 2], [3, 4]]"; each number a decimal in a
        // double's range with an optional '+' or '-' (inf, infinity and nan
        // included, as std::from_chars reads them; a value past the doubles
        // or below their least subnormal such as 1e400 or 1e-400 refused as
        // matrix_number; hexadecimal is no number here: "0x1" stops at the
        // x as matrix_syntax), spaces anywhere
        // between the tokens. "[]" is 0 × 0, "[[]]" 1 × 0. Rows of different
        // lengths, a missing bracket or comma, or a number that does not
        // read: parse_error at its byte
        SGCL_API static expected<matrix, parse_error> parse(string_view text) noexcept;

        SGCL_INLINE_HOT size_t rows() const noexcept {
            return _rows;
        }

        SGCL_INLINE_HOT size_t columns() const noexcept {
            return _columns;
        }

        // rows × columns
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _elements.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _elements.empty();
        }

        // The element of row i and column j: unchecked in Release, asserted
        // in Debug
        SGCL_INLINE_HOT double& operator()(size_t i, size_t j) noexcept {
            assert(i < _rows && j < _columns && "sgcl::math::matrix: an index past its shape");
            return _elements.data()[i * _columns + j];
        }

        SGCL_INLINE_HOT double operator()(size_t i, size_t j) const noexcept {
            assert(i < _rows && j < _columns && "sgcl::math::matrix: an index past its shape");
            return _elements.data()[i * _columns + j];
        }

        // The elements row by row
        SGCL_INLINE_HOT double* data() noexcept {
            return _elements.data();
        }

        SGCL_INLINE_HOT const double* data() const noexcept {
            return _elements.data();
        }

        // The matrix as a view that holds its buffer: alive while the view
        // lives, whatever happens to the matrix
        SGCL_API mdslice<double, 2> view() noexcept;

        SGCL_API mdslice<const double, 2> view() const noexcept;

        SGCL_INLINE_HOT operator mdslice<const double, 2>() const noexcept {
            return view();
        }

        SGCL_API matrix transposed() const;

        // Element by element, the shapes equal (invalid_argument otherwise)
        SGCL_API matrix& operator+=(const mdslice<const double, 2>& b);

        SGCL_API matrix& operator-=(const mdslice<const double, 2>& b);

        SGCL_API matrix& operator*=(double s) noexcept;

        SGCL_API matrix& operator/=(double s) noexcept;

        // The same shape and the same elements (NaN equal to nothing, as
        // doubles compare)
        friend SGCL_API bool operator==(const matrix& a, const matrix& b) noexcept;

        // The operators of matrices: argument-dependent lookup finds these
        // for an expression with a matrix, and core's operators of a view
        // (sgcl::detail::MdsliceArithmetic<double>, below) for one with a
        // view, both the same functions (DESIGN 1015).
        //
        // The product of two matrices (a.columns() == b.rows()): packed panels
        // and a register-blocked kernel (NEON FMA on arm64), split over the
        // scheduler's workers past 2^21 multiply-adds; the order of every sum is
        // the same whatever the split, so the result is too
        friend matrix operator*(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
            return detail::multiply(a, b);
        }

        // A matrix times a vector (x.size() == a.columns())
        friend vector<double> operator*(const mdslice<const double, 2>& a, span<const double> x) {
            return detail::multiply(a, x);
        }

        friend matrix operator*(const mdslice<const double, 2>& a, double s) {
            return detail::multiply(a, s);
        }

        friend matrix operator*(double s, const mdslice<const double, 2>& a) {
            return detail::multiply(s, a);
        }

        friend matrix operator/(const mdslice<const double, 2>& a, double s) {
            return detail::divide(a, s);
        }

        // Element by element, the shapes equal
        friend matrix operator+(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
            return detail::add(a, b);
        }

        friend matrix operator-(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
            return detail::subtract(a, b);
        }

        friend matrix operator-(const mdslice<const double, 2>& a) {
            return detail::negate(a);
        }

        // "[[1, 2], [3, 4]]": each number the shortest text that reads back
        // as it (std::to_chars), a NaN "nan" or "-nan" by its sign, so
        // parse(to_string()) is the same matrix bit for bit
        SGCL_API string to_string() const;

    private:
        friend struct detail::MatrixAccess;

        // parse's body over the characters where they lie (DESIGN 943)
        SGCL_API static expected<matrix, parse_error> _parse(string_view text) noexcept;

        vector<double> _elements;
        size_t _rows = 0;
        size_t _columns = 0;
    };
}

namespace sgcl::inline v1::detail {
    // The operators of views of doubles (core's mdslice, DESIGN 1015): the
    // overloads of matrix's own, so an expression of views answers as one
    // with a matrix. Declared here, beside matrix and its view(), before
    // anything of the library could ask for them
    template<>
    struct MdsliceArithmetic<double> {
        static math::matrix multiply(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
            return math::detail::multiply(a, b);
        }

        static vector<double> multiply(const mdslice<const double, 2>& a, span<const double> x) {
            return math::detail::multiply(a, x);
        }

        static math::matrix multiply(const mdslice<const double, 2>& a, double s) {
            return math::detail::multiply(a, s);
        }

        static math::matrix multiply(double s, const mdslice<const double, 2>& a) {
            return math::detail::multiply(s, a);
        }

        static math::matrix divide(const mdslice<const double, 2>& a, double s) {
            return math::detail::divide(a, s);
        }

        static math::matrix add(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
            return math::detail::add(a, b);
        }

        static math::matrix subtract(const mdslice<const double, 2>& a, const mdslice<const double, 2>& b) {
            return math::detail::subtract(a, b);
        }

        static math::matrix negate(const mdslice<const double, 2>& a) {
            return math::detail::negate(a);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::matrix) == 40);
    static_assert(alignof(sgcl::math::matrix) == 8);
}
#endif
// ABI layout end
