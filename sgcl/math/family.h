//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of math (DESIGN 734, 786, 789, MIXINS.md §2–§3): a class is a
// member by one line in its body, `using families =
// sgcl::families<math::family::vec>;`, and its contract met, checked where
// it is passed (req::declares<T, math::family::x>). Membership is nominal: a
// type with the methods and no line is refused. All eight families are
// static — a distribution, a vector or a rectangle is called per value, an
// accumulator per observation —, so a function takes the full class,
// `const req::declares<math::family::x> auto&` (`req::declares<math::
// family::accumulator> auto&` where it adds), or a template parameter where
// two arguments and the result are one class (lerp); no interface value
// exists. The shared code is three providers, mixin::vec<D>, mixin::mat<D>
// and mixin::rectangle<D> (math/mixin/); the other five families have none.
// No family implies another.
//
// The contracts name the module's types and the core's containers by their
// declarations only (core/types.h and the forward declarations below): the
// light headers that carry a line (distributions.h, geometry.h) need not
// parse the containers to declare it; a contract is checked where the
// member's header, which defines what it returns, is in.
#pragma once

#include <sgcl/core/aliases.h>   // pair
#include <sgcl/core/types.h>     // vector

#include <concepts>
#include <cstdint>

namespace sgcl::inline v1 {
    template<class T, class E>
    class expected;

}

namespace sgcl::inline v1::math {
    class error;   // error.h: what a solve gives when the numbers decide against it (DESIGN 1015)
    class random;
    struct point;
    struct rect;
}

namespace sgcl::inline v1::math::detail {
    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class D>
    concept DistributionContract = requires(const D& d, random& r) {
        { d.mean() } -> std::same_as<double>;
        { d.variance() } -> std::same_as<double>;
        { d.quantile(0.5) };   // a double, or the uint64_t of a discrete one (the least k with cdf(k) >= p)
        { d.isf(0.5) };
        { d.sample(r) };
    };

    // The vector made of its components, one float each, as many as the
    // fields it has (x and y; z; w with z), by direct-list-initialization,
    // V{…}, an explicit constructor or an aggregate alike: the form in which
    // lerp's body builds its result (zip_components, mixin/vec.h), so a
    // class that meets this is built there too
    template<class V>
    concept FromComponents = (requires(const V& v) { v.z; v.w; } && requires(float f) { V{f, f, f, f}; })
        || (requires(const V& v) { v.z; } && !requires(const V& v) { v.w; } && requires(float f) { V{f, f, f}; })
        || (!requires(const V& v) { v.z; } && !requires(const V& v) { v.w; } && requires(float f) { V{f, f}; });

    template<class V>
    concept VecContract = FromComponents<V> && requires(const V& v, float f) {
        { v.x } -> std::convertible_to<float>;
        { v.y } -> std::convertible_to<float>;
        { v.dot(v) } -> std::same_as<float>;
        { v - v } -> std::same_as<V>;
        { v / f } -> std::same_as<V>;
        { v.length() } -> std::same_as<float>;
        { v.normalized() } -> std::same_as<V>;
    };

    template<class M>
    concept MatContract = requires(const M& m) {
        { m.columns[0] };
        { m * m } -> std::same_as<M>;
        { m.transposed() } -> std::same_as<M>;
        { m.data() } -> std::same_as<const float*>;
        { M::identity() } -> std::same_as<M>;
    };

    template<class R>
    concept RectangleContract = requires(const R& r) {
        { r.x };
        { r.y };
        { r.is_empty() } -> std::same_as<bool>;
        { r.right() };
        { r.bottom() };
        { r.contains(r) } -> std::same_as<bool>;
        { r.intersects(r) } -> std::same_as<bool>;
    };

    template<class B>
    concept BezierContract = requires(const B& b, float t) {
        { b.at(t) } -> std::same_as<point>;
        { b.derivative(t) } -> std::same_as<point>;
        { b.split(t) } -> std::same_as<pair<B, B>>;
        { b.bounds() } -> std::same_as<rect>;
        { b.flatten() } -> std::same_as<vector<point>>;
    };

    template<class E>
    concept EigenContract = requires(const E& e) {
        { e.ok() } -> std::same_as<bool>;
        { e.values() };
        { e.vectors() };
    };

    template<class F>
    concept FactorizationContract = requires(const F& f, span<const double> b) {
        { f.solve(b) } -> std::same_as<expected<vector<double>, error>>;
    };

    template<class A>
    concept AccumulatorContract = requires(A& a, const A& c) {
        { a.merge(c) };   // add is each one's own (a value; a pair of values)
        { c.count() } -> std::same_as<uint64_t>;
    };
}

// The tags, each with its contract over the full class: what a function
// over `req::declares<math::family::x> auto&` may call by name
namespace sgcl::inline v1::math::family {
    // A probability distribution: mean() and variance(), quantile(p) and
    // isf(q), the inverses of the distribution function and of its
    // complement (a double, or a count of a discrete one: the least k with
    // cdf(k) >= p, sf(k) <= q), sample(random&), a draw. cdf and sf take
    // the kind's argument (a double, or a count), pdf and log_pdf belong to
    // the continuous ones, pmf and log_pmf to the discrete ones: called with
    // the kind's argument, outside the contract (normal, lognormal, uniform,
    // exponential, gamma_dist, beta_dist, chi_squared, student_t, fisher_f,
    // binomial, poisson)
    struct distribution {
        template<class T>
        static constexpr bool contract = detail::DistributionContract<T>;
    };

    // A vector of floats: the public fields x, y (z, w as it has them, the
    // names of GLSL and glm), made of its components (V{x, y}, …), dot(v),
    // the difference a - b and the quotient a / k of its own class, length()
    // and normalized() (vec2, vec3, vec4). mixin::vec gives length_squared,
    // length, distance and normalized over dot, - and /
    struct vec {
        template<class T>
        static constexpr bool contract = detail::VecContract<T>;
    };

    // A small matrix of floats, column-major: columns, the product of two,
    // transposed(), data() the floats column after column, M::identity()
    // (mat3, mat4). mixin::mat gives identity() and data()
    struct mat {
        template<class T>
        static constexpr bool contract = detail::MatContract<T>;
    };

    // A rectangle along the axes: x and y, is_empty(), right() and bottom(),
    // contains(r) and intersects(r) of another of its class (rect,
    // int_rect). mixin::rectangle gives the two questions over the edges
    struct rectangle {
        template<class T>
        static constexpr bool contract = detail::RectangleContract<T>;
    };

    // A Bézier curve of the plane: at(t) and derivative(t), split(t) into
    // two curves of its class, bounds() the tight rectangle, flatten() a
    // polyline (quadratic_bezier, cubic_bezier)
    struct bezier {
        template<class T>
        static constexpr bool contract = detail::BezierContract<T>;
    };

    // The eigenvalues and eigenvectors of a matrix: ok(), values(),
    // vectors(), each of the class's own type (eigen, eigen_symmetric)
    struct eigen_decomposition {
        template<class T>
        static constexpr bool contract = detail::EigenContract<T>;
    };

    // A factorization that solves A x = b, in the least-squares sense where
    // A is not square: solve(b) (lu, cholesky, qr, svd)
    struct factorization {
        template<class T>
        static constexpr bool contract = detail::FactorizationContract<T>;
    };

    // A statistic of numbers added one at a time: merge(other) takes in
    // another of its class as if its values had been added here, count() is
    // how many were added; add is each class's own (a value; a pair of
    // values for paired_summary). A value: a copy is a snapshot (summary,
    // paired_summary, t_digest, histogram)
    struct accumulator {
        template<class T>
        static constexpr bool contract = detail::AccumulatorContract<T>;
    };
}
