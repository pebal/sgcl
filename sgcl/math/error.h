//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// What the numbers decided when a computation of the module gave no result
// (DESIGN 1015): a matrix that is singular or not positive definite, an
// iteration that did not converge, a function that gave NaN, a bound of
// the options reached. The error of linalg's factorizations and solvers,
// of integrate.h and of optimize.h; text that is not a number is a
// parse_error, a graph's cycle a cycle_error. A mistake of the program (shapes
// that do not fit, a negative tolerance where none is allowed) throws
// instead.
namespace sgcl::inline v1::math {
    // Why: one code per reason the module's functions give. New codes go
    // at the end
    enum class SGCL_TYPE_VISIBLE errc : uint8_t {
        singular = 1,            // lu: a pivot exactly zero
        not_positive_definite,   // cholesky: a pivot not above zero
        rank_deficient,          // qr without pivoting: a zero on R's diagonal
        no_convergence,          // the iteration of an SVD, a step or an interval too small for the tolerance
        not_finite,              // the function, its derivative, the gradient, the residuals or the Jacobian gave NaN
                                 // (or infinity where the method cannot go on), a bound is NaN, the matrix holds one
        no_sign_change,          // find_root: f(a) and f(b) of the same sign
        limit_reached,           // max_iterations, max_intervals or max_steps reached before the tolerance
        zero_derivative,         // newton: a zero derivative with no bracket to fall back on
        infinite_bound           // integrate_singular: an infinite bound (integrate takes those)
    };

    namespace detail {
        struct ErrorAccess;
    }

    // The code and the function's sentence ("lu::solve: the matrix is
    // singular"). A value of 16 bytes: copied, compared, held in an
    // expected; nothing allocated until message()
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;

        // An error of the code with the code's own sentence ("math: the
        // matrix is singular"): what a program's member of a family of the
        // module (a factorization of its own) answers. A value outside the
        // enumerators gets "math: an error of an unknown code". The
        // library's errors carry a sentence naming their function, so ==
        // tells them apart from this one; compare code() where only the
        // kind matters
        constexpr explicit error(errc code) noexcept
        : _text(_sentence(code))
        , _code(code) {
        }

        SGCL_INLINE_HOT constexpr errc code() const noexcept {
            return _code;
        }

        // The sentence, its function's name first
        SGCL_API string message() const;

        // The same code and the same sentence
        SGCL_INLINE_HOT friend bool operator==(const error& a, const error& b) noexcept {
            return a._code == b._code && std::string_view(a._text) == std::string_view(b._text);
        }

    private:
        friend struct detail::ErrorAccess;

        // A sentence of the library's own, a static literal
        SGCL_INLINE_HOT constexpr error(errc code, const char* text) noexcept
        : _text(text)
        , _code(code) {
        }

        // The code's own sentence, a static literal for every value
        static constexpr const char* _sentence(errc code) noexcept {
            switch (code) {
            case errc::singular: return "math: the matrix is singular";
            case errc::not_positive_definite: return "math: the matrix is not positive definite";
            case errc::rank_deficient: return "math: the matrix is rank-deficient";
            case errc::no_convergence: return "math: the iteration did not converge";
            case errc::not_finite: return "math: a value is not finite (NaN or infinity)";
            case errc::no_sign_change: return "math: the function has the same sign at both ends of the interval";
            case errc::limit_reached: return "math: a limit of the options was reached";
            case errc::zero_derivative: return "math: the derivative is zero";
            case errc::infinite_bound: return "math: a bound is infinite";
            }
            return "math: an error of an unknown code";
        }

        const char* _text;
        errc _code;
    };

    namespace detail {
        // The library's door to the constructor: a literal sentence only
        struct ErrorAccess {
            template<size_t N>
            SGCL_INLINE_HOT static constexpr error make(errc code, const char (&text)[N]) noexcept {
                return error(code, text);
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::error) == 16);
    static_assert(alignof(sgcl::math::error) == 8);
}
#endif
// ABI layout end
