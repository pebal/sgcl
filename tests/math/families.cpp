//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math: the families of the module (DESIGN 653, 734, 789; MIXINS.md §9):
// every member lists its family by its line and meets the contract
// (math/family.h), a type outside the family does not, a look-alike of the
// program's with the methods and no line is refused and so is a liar with
// the line and not the contract (membership is nominal); every operation of
// every family is called through the form a function takes, `const
// req::declares<F> auto&` (`req::declares<F> auto&` for an accumulator, to
// which it adds), on every member and on a minimal class of the test's own
// with the line and the contract alone — the guard that nothing asks more of
// a member than its contract; the three providers in the form of MIXINS §6
// and their comparison in the form of §7; the members keep their layout and
// their manners (a copy of bytes, ==, the curves aggregates again); the
// methods the providers carry give what the members' own bodies gave, bit
// for bit; lerp over the family, a program's vector included; the six
// factorization handles in the atomic protocol.
#include <tests/types.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/math/math.h>

#include <array>
#include <cmath>
#include <compare>
#include <cstring>
#include <limits>
#include <numbers>
#include <random>
#include <type_traits>
#include <vector>

using math::vec2;
using math::vec3;
using math::vec4;

namespace {
    // ------------------------------------------------------------ the program's classes, one of each kind per family
    // A minimal class per family: the line and the contract, nothing else
    // (a program's member); a look-alike: the contract without the line; a
    // liar: the line without the whole contract

    // A fair coin: 0 or 1, each half the time
    struct MinDistribution {
        using families = sgcl::families<math::family::distribution>;

        double mean() const noexcept {
            return 0.5;
        }

        double variance() const noexcept {
            return 0.25;
        }

        // the least k with cdf(k) >= p
        uint64_t quantile(double p) const noexcept {
            return p <= 0.5 ? 0 : 1;
        }

        // the least k with sf(k) <= q
        uint64_t isf(double q) const noexcept {
            return q >= 0.5 ? 0 : 1;
        }

        uint64_t sample(math::random& r) const noexcept {
            return r.next_uint64() & 1;
        }
    };

    struct LookAlikeDistribution {
        double mean() const noexcept;
        double variance() const noexcept;
        double quantile(double) const noexcept;
        double isf(double) const noexcept;
        double sample(math::random&) const noexcept;
    };

    struct LiarDistribution {   // no sample
        using families = sgcl::families<math::family::distribution>;

        double mean() const noexcept;
        double variance() const noexcept;
        double quantile(double) const noexcept;
        double isf(double) const noexcept;
    };

    // A vector of the program's through the provider: dot, - and / its own,
    // length, length_squared, distance and normalized the provider's; its
    // own defaulted == and <=> beside the provider (MIXINS §7, §9)
    struct MinVec : public math::mixin::vec<MinVec> {
        using families = sgcl::families<math::family::vec>;

        float x = 0;
        float y = 0;

        constexpr MinVec() noexcept = default;

        constexpr MinVec(float x, float y) noexcept
        : x(x)
        , y(y) {
        }

        constexpr float dot(const MinVec& v) const noexcept {
            return x * v.x + y * v.y;
        }

        friend constexpr MinVec operator-(const MinVec& a, const MinVec& b) noexcept {
            return {a.x - b.x, a.y - b.y};
        }

        friend constexpr MinVec operator/(const MinVec& a, float k) noexcept {
            return {a.x / k, a.y / k};
        }

        friend constexpr bool operator==(const MinVec&, const MinVec&) noexcept = default;
        friend constexpr auto operator<=>(const MinVec&, const MinVec&) noexcept = default;
    };

    struct LookAlikeVector {
        float x = 0;
        float y = 0;

        LookAlikeVector() = default;

        LookAlikeVector(float x, float y)
        : x(x)
        , y(y) {
        }

        float dot(const LookAlikeVector& v) const noexcept {
            return x * v.x + y * v.y;
        }

        friend LookAlikeVector operator-(const LookAlikeVector& a, const LookAlikeVector& b) noexcept {
            return {a.x - b.x, a.y - b.y};
        }

        friend LookAlikeVector operator/(const LookAlikeVector& a, float k) noexcept {
            return {a.x / k, a.y / k};
        }

        float length() const noexcept {
            return std::sqrt(dot(*this));
        }

        LookAlikeVector normalized() const noexcept {
            return *this / length();
        }
    };

    struct LiarVector {   // the line and the fields, no arithmetic
        using families = sgcl::families<math::family::vec>;

        float x = 0;
        float y = 0;
    };

    // Three fields and a constructor of two: the body of lerp could not
    // build it, so the contract refuses it (FromComponents)
    struct ShortVector {
        using families = sgcl::families<math::family::vec>;

        float x = 0;
        float y = 0;
        float z = 0;

        ShortVector(float x, float y)
        : x(x)
        , y(y) {
        }

        float dot(const ShortVector& v) const noexcept {
            return x * v.x + y * v.y + z * v.z;
        }

        friend ShortVector operator-(const ShortVector& a, const ShortVector&) noexcept {
            return a;
        }

        friend ShortVector operator/(const ShortVector& a, float) noexcept {
            return a;
        }

        float length() const noexcept {
            return 0;
        }

        ShortVector normalized() const noexcept {
            return *this;
        }
    };

    // The line, the contract's members and an explicit constructor of its
    // components: the contract asks V{x, y}, direct-list-initialization,
    // which an explicit constructor serves, and lerp's body builds its
    // result in that form, so lerp takes it (on a6b8438e6 the body's
    // return {…} chose the explicit constructor in copy-list-initialization,
    // a hard error inside the library after the requires clause held)
    struct ExplicitVector {
        using families = sgcl::families<math::family::vec>;

        float x = 0;
        float y = 0;

        explicit ExplicitVector(float x, float y) noexcept
        : x(x)
        , y(y) {
        }

        float dot(const ExplicitVector& v) const noexcept {
            return x * v.x + y * v.y;
        }

        friend ExplicitVector operator-(const ExplicitVector& a, const ExplicitVector& b) noexcept {
            return ExplicitVector(a.x - b.x, a.y - b.y);
        }

        friend ExplicitVector operator/(const ExplicitVector& a, float k) noexcept {
            return ExplicitVector(a.x / k, a.y / k);
        }

        float length() const noexcept {
            return std::sqrt(dot(*this));
        }

        ExplicitVector normalized() const noexcept {
            float l = length();
            return l > 0 ? *this / l : *this;
        }
    };

    // A class of the program's derived from a member: it inherits the line
    // (DESIGN 784) and fails the contract (its difference is a vec2), so it
    // is no vec and reaches no lerp; it compares as the vec2 it is
    struct DerivedVec : public vec2 {
        using vec2::vec2;
    };

    // A 2×2 matrix of floats, column-major, the identity by default
    struct MinMat {
        using families = sgcl::families<math::family::mat>;

        vec2 columns[2] = {{1, 0}, {0, 1}};

        static constexpr MinMat identity() noexcept {
            return {};
        }

        friend constexpr MinMat operator*(const MinMat& a, const MinMat& b) noexcept {
            MinMat r;
            for (int c = 0; c < 2; ++c) {
                r.columns[c] = vec2(a.columns[0].x * b.columns[c].x + a.columns[1].x * b.columns[c].y,
                                    a.columns[0].y * b.columns[c].x + a.columns[1].y * b.columns[c].y);
            }
            return r;
        }

        constexpr MinMat transposed() const noexcept {
            MinMat r;
            r.columns[0] = {columns[0].x, columns[1].x};
            r.columns[1] = {columns[0].y, columns[1].y};
            return r;
        }

        const float* data() const noexcept {
            return &columns[0].x;
        }
    };

    struct LookAlikeMat {
        vec2 columns[2];

        static LookAlikeMat identity() noexcept;
        friend LookAlikeMat operator*(const LookAlikeMat&, const LookAlikeMat&) noexcept;
        LookAlikeMat transposed() const noexcept;
        const float* data() const noexcept;
    };

    struct LiarMat {   // no product
        using families = sgcl::families<math::family::mat>;

        vec2 columns[2];

        static LiarMat identity() noexcept;
        LiarMat transposed() const noexcept;
        const float* data() const noexcept;
    };

    // A rectangle of whole cells
    struct MinRect {
        using families = sgcl::families<math::family::rectangle>;

        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;

        bool is_empty() const noexcept {
            return width <= 0 || height <= 0;
        }

        int right() const noexcept {
            return x + width;
        }

        int bottom() const noexcept {
            return y + height;
        }

        bool contains(const MinRect& r) const noexcept {
            return !is_empty() && !r.is_empty() && r.x >= x && r.y >= y && r.right() <= right() && r.bottom() <= bottom();
        }

        bool intersects(const MinRect& r) const noexcept {
            return !is_empty() && !r.is_empty() && r.x < right() && x < r.right() && r.y < bottom() && y < r.bottom();
        }
    };

    struct LookAlikeRect {
        int x, y;
        bool is_empty() const noexcept;
        int right() const noexcept;
        int bottom() const noexcept;
        bool contains(const LookAlikeRect&) const noexcept;
        bool intersects(const LookAlikeRect&) const noexcept;
    };

    struct LiarRect {   // no intersects
        using families = sgcl::families<math::family::rectangle>;

        int x, y;
        bool is_empty() const noexcept;
        int right() const noexcept;
        int bottom() const noexcept;
        bool contains(const LiarRect&) const noexcept;
    };

    // A curve of degree one: the segment from a to b
    struct MinCurve {
        using families = sgcl::families<math::family::bezier>;

        math::point a;
        math::point b;

        math::point at(float t) const noexcept {
            return a + (b - a) * t;
        }

        math::point derivative(float) const noexcept {
            return b - a;
        }

        pair<MinCurve, MinCurve> split(float t) const noexcept {
            math::point m = at(t);
            return {MinCurve{a, m}, MinCurve{m, b}};
        }

        math::rect bounds() const noexcept {
            return math::rect::from_points(a, b);
        }

        vector<math::point> flatten() const {
            return {a, b};
        }
    };

    struct LookAlikeCurve {
        math::point at(float) const noexcept;
        math::point derivative(float) const noexcept;
        pair<LookAlikeCurve, LookAlikeCurve> split(float) const noexcept;
        math::rect bounds() const noexcept;
        vector<math::point> flatten() const;
    };

    struct LiarCurve {   // no flatten
        using families = sgcl::families<math::family::bezier>;

        math::point at(float) const noexcept;
        math::point derivative(float) const noexcept;
        pair<LiarCurve, LiarCurve> split(float) const noexcept;
        math::rect bounds() const noexcept;
    };

    // The eigenproblem of diag(1, 2)
    struct MinEigen {
        using families = sgcl::families<math::family::eigen_decomposition>;

        bool ok() const noexcept {
            return true;
        }

        std::array<double, 2> values() const noexcept {
            return {1, 2};
        }

        std::array<double, 4> vectors() const noexcept {
            return {1, 0, 0, 1};
        }
    };

    struct LookAlikeEigen {
        bool ok() const noexcept;
        std::array<double, 2> values() const noexcept;
        std::array<double, 4> vectors() const noexcept;
    };

    struct LiarEigen {   // ok() not a bool
        using families = sgcl::families<math::family::eigen_decomposition>;

        int ok() const noexcept;
        std::array<double, 2> values() const noexcept;
        std::array<double, 4> vectors() const noexcept;
    };

    // The factorization of diag(2, 4, 8, …): x_i = b_i / 2^(i+1); a b
    // holding a NaN fails, through the family, with an error of the
    // program's own made from its code
    struct MinSolver {
        using families = sgcl::families<math::family::factorization>;

        expected<vector<double>, math::error> solve(span<const double> b) const {
            for (double v : b) {
                if (v != v) {
                    return unexpected(math::error(math::errc::not_finite));
                }
            }
            vector<double> x;
            double d = 2;
            for (double v : b) {
                x.push_back(v / d);
                d *= 2;
            }
            return x;
        }
    };

    struct LookAlikeSolver {
        expected<vector<double>, math::error> solve(span<const double> b) const;
    };

    struct LiarSolver {   // the solution without its error
        using families = sgcl::families<math::family::factorization>;

        vector<double> solve(span<const double> b) const;
    };

    // A count and a sum
    struct MinAccumulator {
        using families = sgcl::families<math::family::accumulator>;

        uint64_t n = 0;
        double sum = 0;

        void add(double v) noexcept {
            ++n;
            sum += v;
        }

        void merge(const MinAccumulator& other) noexcept {
            n += other.n;
            sum += other.sum;
        }

        uint64_t count() const noexcept {
            return n;
        }
    };

    struct LookAlikeAccumulator {
        void merge(const LookAlikeAccumulator&) noexcept;
        uint64_t count() const noexcept;
    };

    struct LiarAccumulator {   // a count of the wrong type
        using families = sgcl::families<math::family::accumulator>;

        void merge(const LiarAccumulator&) noexcept;
        int count() const noexcept;
    };

    // ------------------------------------------------------------ the operations, through the form a function takes
    // Every operation of each family's contract, called by name on the full
    // class, as a function of the library or of the program does

    struct DistributionProbe {
        double mean;
        double variance;
        double quantile;
        double isf;
        double sample;
    };

    DistributionProbe probe(const req::declares<math::family::distribution> auto& d, math::random& r) {
        return {d.mean(), d.variance(), double(d.quantile(0.5)), double(d.isf(0.5)), double(d.sample(r))};
    }

    struct VecProbe {
        float x;
        float y;
        float dot;              // a·a
        float difference;       // the length of a - b
        float half;             // x of a / 2
        float length;
        float normalized;       // its length
        float lerp_x;           // lerp(a, b, 1/2), the library's function over the family
    };

    VecProbe probe(const req::declares<math::family::vec> auto& a, const req::declares<math::family::vec> auto& b) {
        return {float(a.x), float(a.y), a.dot(a), (a - b).length(), float((a / 2.0f).x), a.length(), a.normalized().length(),
                float(math::lerp(a, b, 0.5f).x)};
    }

    // The floats of m, as many as its columns hold: the columns' count times
    // the floats of one column
    template<class M>
    constexpr size_t floats =
        std::extent_v<decltype(M::columns)> * (sizeof(std::remove_extent_t<decltype(M::columns)>) / sizeof(float));
    static_assert(floats<math::mat3> == 9 && floats<math::mat4> == 16);

    // identity() * m == m, (m * m)ᵀ == mᵀ * mᵀ, both read through data(); the
    // transposed's float at index 1 (row 1 of column 0: m(0, 1))
    struct MatProbe {
        bool identity_neutral;
        bool product_transposes;
        float transposed_1;
    };

    MatProbe probe(const req::declares<math::family::mat> auto& m) {
        using M = std::remove_cvref_t<decltype(m)>;
        auto same_floats = [](const M& a, const M& b) {
            for (size_t i = 0; i < floats<M>; ++i) {
                if (a.data()[i] != b.data()[i]) {
                    return false;
                }
            }
            return true;
        };
        (void)m.columns[0];
        return {same_floats(M::identity() * m, m), same_floats((m * m).transposed(), m.transposed() * m.transposed()),
                m.transposed().data()[1]};
    }

    struct RectProbe {
        bool empty;
        double right;
        double bottom;
        bool contains;
        bool intersects;
        bool contains_itself;
    };

    RectProbe probe(const req::declares<math::family::rectangle> auto& a, const req::declares<math::family::rectangle> auto& b) {
        (void)a.x;
        (void)a.y;
        return {a.is_empty(), double(a.right()), double(a.bottom()), a.contains(b), a.intersects(b), a.contains(a)};
    }

    struct CurveProbe {
        math::point start;
        math::point middle;
        math::point end;
        math::point tangent;      // at 1/2
        math::point split_at;     // where the first half ends
        math::rect bounds;
        math::point flat_front;
        math::point flat_back;
    };

    CurveProbe probe(const req::declares<math::family::bezier> auto& c) {
        auto halves = c.split(0.5f);
        auto flat = c.flatten();
        return {c.at(0), c.at(0.5f), c.at(1), c.derivative(0.5f), halves.first.at(1), c.bounds(), flat.front(), flat.back()};
    }

    bool converged(const req::declares<math::family::eigen_decomposition> auto& e) {
        return e.ok();
    }

    auto values_of(const req::declares<math::family::eigen_decomposition> auto& e) {
        return e.values();
    }

    auto vectors_of(const req::declares<math::family::eigen_decomposition> auto& e) {
        return e.vectors();
    }

    expected<vector<double>, math::error> solve_by(const req::declares<math::family::factorization> auto& f, span<const double> b) {
        return f.solve(b);
    }

    void merge_into(req::declares<math::family::accumulator> auto& a, const std::remove_cvref_t<decltype(a)>& b) {
        a.merge(b);
    }

    uint64_t count_of(const req::declares<math::family::accumulator> auto& a) {
        return a.count();
    }

    // ------------------------------------------------------------ helpers of the bit-for-bit checks
    // The same float, NaN equal to NaN: what "the same arithmetic" means
    bool same(float a, float b) {
        return std::memcmp(&a, &b, sizeof a) == 0 || (std::isnan(a) && std::isnan(b));
    }

    template<class V>
    bool same(const V& a, const V& b) {
        bool r = same(a.x, b.x) && same(a.y, b.y);
        if constexpr (requires { a.z; }) {
            r = r && same(a.z, b.z);
        }
        if constexpr (requires { a.w; }) {
            r = r && same(a.w, b.w);
        }
        return r;
    }

    // The bodies the classes had before the provider carried them (DESIGN
    // 653): the length from the dot product, the distance from a vector
    // made of the differences, the components over the length
    float old_length(const vec2& v) {
        return std::sqrt(v.dot(v));
    }

    float old_length(const vec3& v) {
        return std::sqrt(v.dot(v));
    }

    float old_length(const vec4& v) {
        return std::sqrt(v.dot(v));
    }

    vec2 old_normalized(const vec2& v) {
        float l = old_length(v);
        return l > 0 ? vec2(v.x / l, v.y / l) : v;
    }

    vec3 old_normalized(const vec3& v) {
        float l = old_length(v);
        return l > 0 ? vec3(v.x / l, v.y / l, v.z / l) : v;
    }

    vec4 old_normalized(const vec4& v) {
        float l = old_length(v);
        return l > 0 ? vec4(v.x / l, v.y / l, v.z / l, v.w / l) : v;
    }

    float old_distance(const vec2& a, const vec2& b) {
        return old_length(vec2(a.x - b.x, a.y - b.y));
    }

    float old_distance(const vec3& a, const vec3& b) {
        return old_length(vec3(a.x - b.x, a.y - b.y, a.z - b.z));
    }

    float old_distance(const vec4& a, const vec4& b) {
        return old_length(vec4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w));
    }

    // lerp of a vector before the one form over the family: std::lerp of
    // each component, the page's definition
    vec2 old_lerp(const vec2& a, const vec2& b, float t) {
        return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t)};
    }

    vec3 old_lerp(const vec3& a, const vec3& b, float t) {
        return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
    }

    vec4 old_lerp(const vec4& a, const vec4& b, float t) {
        return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t), std::lerp(a.w, b.w, t)};
    }

    // contains and intersects of two rectangles before the provider carried
    // them: the same expression in each class
    template<class R>
    bool old_contains(const R& a, const R& r) {
        return !a.is_empty() && !r.is_empty() && r.x >= a.x && r.y >= a.y && r.right() <= a.right() && r.bottom() <= a.bottom();
    }

    template<class R>
    bool old_intersects(const R& a, const R& r) {
        return !a.is_empty() && !r.is_empty() && r.x < a.right() && a.x < r.right() && r.y < a.bottom() && a.y < r.bottom();
    }

    // Whether a == b compiles
    template<class A, class B>
    concept Comparable = requires(const A& a, const B& b) { a == b; };

    // The forms of lerp a call may take, asked of the overload set
    template<class A, class B, class T>
    concept Lerpable = requires(const A& a, const B& b, T t) { math::lerp(a, b, t); };

    // A V made of two floats in copy-list-initialization, {x, y}: what an
    // explicit constructor refuses
    template<class V>
    concept CopyListFromTwo = requires(void (*take)(V), float f) { take({f, f}); };

    // The 2 × 2 system A x = b of the factorization tests: A = diag(2, 4),
    // b = (2, 4), x = (1, 1)
    math::matrix diagonal_2_4() {
        return {{2, 0}, {0, 4}};
    }
}

// ---------------------------------------------------------------- membership, both ways
// Distributions: the eleven of distributions.h
static_assert(req::declares<math::normal, math::family::distribution>);
static_assert(req::declares<math::lognormal, math::family::distribution>);
static_assert(req::declares<math::uniform, math::family::distribution>);
static_assert(req::declares<math::exponential, math::family::distribution>);
static_assert(req::declares<math::gamma_dist, math::family::distribution>);
static_assert(req::declares<math::beta_dist, math::family::distribution>);
static_assert(req::declares<math::chi_squared, math::family::distribution>);
static_assert(req::declares<math::student_t, math::family::distribution>);
static_assert(req::declares<math::fisher_f, math::family::distribution>);
static_assert(req::declares<math::binomial, math::family::distribution>);
static_assert(req::declares<math::poisson, math::family::distribution>);
static_assert(req::declares<const math::normal&, math::family::distribution>);   // as a parameter sees it
static_assert(req::declares<MinDistribution, math::family::distribution>);
static_assert(!req::declares<math::t_digest, math::family::distribution>);       // a cdf and quantiles of data, not a distribution's
static_assert(!req::declares<math::zipf, math::family::distribution>);           // drawn by random, nothing asked of it
static_assert(!req::declares<LookAlikeDistribution, math::family::distribution>);
static_assert(!req::declares<LiarDistribution, math::family::distribution>);
static_assert(!req::declares<double, math::family::distribution>);
static_assert(math::detail::DistributionContract<LookAlikeDistribution>);   // refused for the line alone

// Vectors of floats
static_assert(req::declares<vec2, math::family::vec>);
static_assert(req::declares<vec3, math::family::vec>);
static_assert(req::declares<vec4, math::family::vec>);
static_assert(req::declares<MinVec, math::family::vec>);
static_assert(!req::declares<math::point, math::family::vec>);        // a place of the plane, not a quantity of the algebra
static_assert(!req::declares<math::quaternion, math::family::vec>);   // a rotation: its normalized() of zero is the identity
static_assert(!req::declares<LookAlikeVector, math::family::vec>);
static_assert(math::detail::VecContract<LookAlikeVector>);
static_assert(!req::declares<LiarVector, math::family::vec>);
static_assert(!req::declares<ShortVector, math::family::vec>);   // three fields, built of two
static_assert(req::declares<ExplicitVector, math::family::vec>);   // V{x, y} through an explicit constructor
static_assert(!CopyListFromTwo<ExplicitVector> && CopyListFromTwo<MinVec>);
static_assert(!req::declares<DerivedVec, math::family::vec>);    // the line inherited, the contract not met
static_assert(!req::declares<float, math::family::vec>);

// Small matrices of floats
static_assert(req::declares<math::mat3, math::family::mat>);
static_assert(req::declares<math::mat4, math::family::mat>);
static_assert(req::declares<MinMat, math::family::mat>);
static_assert(!req::declares<math::matrix, math::family::mat>);   // doubles, row-major, its *= by a number (DESIGN 653)
static_assert(!req::declares<math::affine, math::family::mat>);
static_assert(!req::declares<vec4, math::family::mat>);
static_assert(!req::declares<LookAlikeMat, math::family::mat>);
static_assert(math::detail::MatContract<LookAlikeMat>);
static_assert(!req::declares<LiarMat, math::family::mat>);

// Rectangles
static_assert(req::declares<math::rect, math::family::rectangle>);
static_assert(req::declares<math::int_rect, math::family::rectangle>);
static_assert(req::declares<MinRect, math::family::rectangle>);
static_assert(!req::declares<math::size, math::family::rectangle>);
static_assert(!req::declares<math::int_size, math::family::rectangle>);
static_assert(!req::declares<LookAlikeRect, math::family::rectangle>);
static_assert(math::detail::RectangleContract<LookAlikeRect>);
static_assert(!req::declares<LiarRect, math::family::rectangle>);

// Bézier curves
static_assert(req::declares<math::quadratic_bezier, math::family::bezier>);
static_assert(req::declares<math::cubic_bezier, math::family::bezier>);
static_assert(req::declares<MinCurve, math::family::bezier>);
static_assert(!req::declares<math::easing, math::family::bezier>);   // a timing function, one of whose kinds is a cubic-bezier()
static_assert(!req::declares<LookAlikeCurve, math::family::bezier>);
static_assert(math::detail::BezierContract<LookAlikeCurve>);
static_assert(!req::declares<LiarCurve, math::family::bezier>);

// Eigenproblems
static_assert(req::declares<math::eigen, math::family::eigen_decomposition>);
static_assert(req::declares<math::eigen_symmetric, math::family::eigen_decomposition>);
static_assert(req::declares<MinEigen, math::family::eigen_decomposition>);
static_assert(!req::declares<math::svd, math::family::eigen_decomposition>);
static_assert(!req::declares<LookAlikeEigen, math::family::eigen_decomposition>);
static_assert(math::detail::EigenContract<LookAlikeEigen>);
static_assert(!req::declares<LiarEigen, math::family::eigen_decomposition>);

// Factorizations that solve
static_assert(req::declares<math::lu, math::family::factorization>);
static_assert(req::declares<math::cholesky, math::family::factorization>);
static_assert(req::declares<math::qr, math::family::factorization>);
static_assert(req::declares<math::svd, math::family::factorization>);
static_assert(req::declares<MinSolver, math::family::factorization>);
static_assert(!req::declares<math::eigen, math::family::factorization>);
static_assert(!req::declares<math::matrix, math::family::factorization>);
static_assert(!req::declares<LookAlikeSolver, math::family::factorization>);
static_assert(math::detail::FactorizationContract<LookAlikeSolver>);
static_assert(!req::declares<LiarSolver, math::family::factorization>);

// Accumulators
static_assert(req::declares<math::summary, math::family::accumulator>);
static_assert(req::declares<math::paired_summary, math::family::accumulator>);
static_assert(req::declares<math::t_digest, math::family::accumulator>);
static_assert(req::declares<math::histogram, math::family::accumulator>);
static_assert(req::declares<MinAccumulator, math::family::accumulator>);
static_assert(!req::declares<math::random, math::family::accumulator>);
static_assert(!req::declares<math::normal, math::family::accumulator>);
static_assert(!req::declares<LookAlikeAccumulator, math::family::accumulator>);
static_assert(math::detail::AccumulatorContract<LookAlikeAccumulator>);
static_assert(!req::declares<LiarAccumulator, math::family::accumulator>);

// No family of math implies another, nor one of core's
static_assert(!req::declares<vec2, math::family::rectangle> && !req::declares<math::rect, math::family::vec>);
static_assert(!req::declares<math::mat3, math::family::vec> && !req::declares<math::lu, math::family::eigen_decomposition>);
static_assert(!req::declares<math::summary, math::family::distribution> && !req::declares<math::normal, math::family::bezier>);

// ---------------------------------------------------------------- the members keep their manners
// Nothing of the families is stored: every member is as large as before
// (the ABI layout of the headers says the same, DESIGN 571), and the plain
// values are still bytes that copy and lie out as their floats; the copies
// and moves of every member are as they were (the traits of 1e1447ea8)
static_assert(sizeof(vec2) == 8 && sizeof(vec3) == 12 && sizeof(vec4) == 16);
static_assert(sizeof(math::mat3) == 36 && sizeof(math::mat4) == 64);
static_assert(sizeof(math::rect) == 16 && sizeof(math::int_rect) == 16);
static_assert(sizeof(math::quadratic_bezier) == 24 && sizeof(math::cubic_bezier) == 32);
static_assert(sizeof(math::normal) == 16 && sizeof(math::exponential) == 8 && sizeof(math::binomial) == 16);
static_assert(sizeof(math::summary) == 80 && sizeof(math::paired_summary) == 64 && sizeof(math::t_digest) == 104);
static_assert(sizeof(math::histogram) == 72);
static_assert(sizeof(math::lu) == 8 && sizeof(math::cholesky) == 8 && sizeof(math::qr) == 8 && sizeof(math::svd) == 8);
static_assert(sizeof(math::eigen) == 8 && sizeof(math::eigen_symmetric) == 8);

template<class... T>
constexpr bool trivial_values = ((std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T> && std::is_nothrow_copy_constructible_v<T>
                                  && std::is_nothrow_move_constructible_v<T> && std::is_nothrow_copy_assignable_v<T>
                                  && std::is_nothrow_move_assignable_v<T> && std::is_trivially_destructible_v<T>)
                                 && ...);
static_assert(trivial_values<vec2, vec3, vec4, math::mat3, math::mat4, math::rect, math::int_rect, math::quadratic_bezier,
                             math::cubic_bezier>);
static_assert(trivial_values<math::normal, math::lognormal, math::uniform, math::exponential, math::gamma_dist, math::beta_dist,
                             math::chi_squared, math::student_t, math::fisher_f, math::binomial, math::poisson>);
static_assert(trivial_values<math::summary, math::paired_summary>);
static_assert(std::is_nothrow_default_constructible_v<vec4> && std::is_nothrow_default_constructible_v<math::mat4>);
static_assert(std::is_nothrow_default_constructible_v<math::int_rect> && std::is_nothrow_default_constructible_v<math::cubic_bezier>);
static_assert(std::is_nothrow_default_constructible_v<math::summary> && std::is_nothrow_default_constructible_v<math::paired_summary>);
static_assert(std::is_default_constructible_v<math::normal> && !std::is_nothrow_default_constructible_v<math::normal>);
static_assert(!std::is_default_constructible_v<math::gamma_dist> && !std::is_default_constructible_v<math::histogram>);
static_assert(!std::is_aggregate_v<vec2> && !std::is_aggregate_v<math::mat3> && !std::is_aggregate_v<math::rect>);
static_assert(!std::is_aggregate_v<math::normal> && !std::is_aggregate_v<math::summary>);

// The accumulators that own a buffer: a copy that allocates, a move that
// does not
template<class T>
constexpr bool owning_value = !std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T> && std::is_copy_constructible_v<T>
                              && !std::is_nothrow_copy_constructible_v<T> && std::is_nothrow_move_constructible_v<T>
                              && !std::is_nothrow_copy_assignable_v<T> && std::is_nothrow_move_assignable_v<T>;
static_assert(owning_value<math::t_digest> && owning_value<math::histogram>);
static_assert(std::is_default_constructible_v<math::t_digest> && !std::is_nothrow_default_constructible_v<math::t_digest>);

// The factorizations: one word over their state, a copy shares it
template<class T>
constexpr bool one_word = sizeof(T) == sizeof(void*) && std::is_standard_layout_v<T> && !std::is_trivially_copyable_v<T>
                          && std::is_nothrow_copy_constructible_v<T> && std::is_nothrow_move_constructible_v<T>
                          && std::is_nothrow_copy_assignable_v<T> && std::is_nothrow_move_assignable_v<T>
                          && !std::is_default_constructible_v<T>;
static_assert(one_word<math::lu> && one_word<math::cholesky> && one_word<math::qr> && one_word<math::svd>);
static_assert(one_word<math::eigen> && one_word<math::eigen_symmetric>);

// No member derives a provider without code any more (DESIGN 789): what
// was the empty base of a distribution, a curve, an eigenproblem, a
// factorization and an accumulator is gone, and nothing of it is left
static_assert(std::is_empty_v<math::mixin::vec<vec2>> && std::is_empty_v<math::mixin::mat<math::mat3>>);
static_assert(std::is_empty_v<math::mixin::rectangle<math::rect>>);
static_assert(std::derived_from<vec2, math::mixin::vec<vec2>> && std::derived_from<math::mat4, math::mixin::mat<math::mat4>>);
static_assert(std::derived_from<math::int_rect, math::mixin::rectangle<math::int_rect>>);

// ---------------------------------------------------------------- the providers in the form of MIXINS §6 and §7
// A public default constructor, a protected copy: a provider is never
// taken by value, while the member's own copy is unchanged
static_assert(std::is_nothrow_default_constructible_v<math::mixin::vec<vec2>> && !std::is_copy_constructible_v<math::mixin::vec<vec2>>);
static_assert(std::is_nothrow_default_constructible_v<math::mixin::mat<math::mat3>>
              && !std::is_copy_constructible_v<math::mixin::mat<math::mat3>>);
static_assert(std::is_nothrow_default_constructible_v<math::mixin::rectangle<math::rect>>
              && !std::is_copy_constructible_v<math::mixin::rectangle<math::rect>>);
static_assert(!std::is_copy_assignable_v<math::mixin::vec<vec2>> && !std::is_copy_assignable_v<math::mixin::rectangle<math::int_rect>>);
static_assert(std::is_nothrow_default_constructible_v<math::mixin::vec<MinVec>> && !std::is_copy_constructible_v<math::mixin::vec<MinVec>>);

// The comparison (MIXINS §7, DESIGN 674): the members' own defaulted ==
// compare their fields, through the provider's, which compares only two
// provider subobjects of one class; a class with its own defaulted <=>
// keeps it beside the provider (MinVec)
static_assert(vec2(1, 2) == vec2(1, 2) && vec2(1, 2) != vec2(1, 3) && vec2(1, 2) != vec2(0, 2));
static_assert(vec4(1, 2, 3, 4) == vec4(1, 2, 3, 4) && vec4(1, 2, 3, 4) != vec4(1, 2, 3, 5));
static_assert(math::mat3() == math::mat3() && math::mat3() != math::mat3::identity() * math::mat3(vec3(2, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1)));
static_assert(math::rect(0, 0, 1, 1) == math::rect(0, 0, 1, 1) && math::rect(0, 0, 1, 1) != math::rect(0, 0, 1, 2));
static_assert(math::int_rect(0, 0, 1, 1) != math::int_rect(1, 0, 1, 1));
static_assert(std::equality_comparable<vec2> && std::equality_comparable<math::mat3> && std::equality_comparable<math::int_rect>);
static_assert(!std::equality_comparable_with<vec2, vec3> && !std::equality_comparable_with<vec3, vec4>);
static_assert(!std::equality_comparable_with<math::mat3, math::mat4>);
static_assert(!std::equality_comparable_with<math::int_rect, math::rect> && !Comparable<math::int_rect, math::rect>);
static_assert(!Comparable<math::quadratic_bezier, math::cubic_bezier>);
static_assert(!std::three_way_comparable<vec2>);   // none before, none now
static_assert(std::three_way_comparable<MinVec, std::partial_ordering>);
static_assert((MinVec(1, 2) <=> MinVec(1, 3)) < 0 && (MinVec(2, 0) <=> MinVec(1, 9)) > 0);
static_assert(std::is_eq(MinVec(1, 2) <=> MinVec(1, 2)) && MinVec(1, 2) == MinVec(1, 2) && MinVec(1, 2) != MinVec(2, 1));
// A member compared with a provider of its class, or two providers of
// different classes: no operator (yesterday the non-template == of the
// provider took both, always equal)
static_assert(!Comparable<vec2, math::mixin::vec<vec2>> && !Comparable<math::mixin::vec<vec2>, vec2>);
static_assert(!Comparable<DerivedVec, math::mixin::vec<vec2>> && !Comparable<math::mat3, math::mixin::mat<math::mat3>>);
static_assert(!Comparable<math::rect, math::mixin::rectangle<math::rect>>);
static_assert(!Comparable<math::mixin::vec<vec2>, math::mixin::vec<vec3>>);
static_assert(!Comparable<vec2, vec3> && Comparable<vec3, vec3>);
static_assert(!Comparable<math::rect, math::int_rect> && Comparable<math::int_rect, math::int_rect>);
static_assert(!Comparable<math::mat3, math::mat4>);

// A class of the program's derived from a member compares as the member,
// through the member's own ==
static_assert(DerivedVec(1, 2) == DerivedVec(1, 2) && DerivedVec(1, 2) != DerivedVec(1, 3));

// The curves are aggregates again (DESIGN 786 Q7: their constructors were
// there only because the provider's base broke aggregate initialization):
// positionally, with the points in braces, designated, in part, with
// parentheses; the layout as before
static_assert(std::is_aggregate_v<math::quadratic_bezier> && std::is_aggregate_v<math::cubic_bezier>);
static_assert(std::is_nothrow_default_constructible_v<math::quadratic_bezier>);
static_assert(std::is_constructible_v<math::quadratic_bezier, math::point, math::point, math::point>);
static_assert(std::is_constructible_v<math::cubic_bezier, math::point, math::point, math::point, math::point>);
static_assert(math::quadratic_bezier{.p0 = {0, 0}, .p1 = {1, 2}, .p2 = {2, 0}}.p1 == math::point(1, 2));
static_assert(math::cubic_bezier{.p0 = {0, 0}, .p3 = {4, 0}}.p1 == math::point());   // the points not named at the origin
static_assert(math::quadratic_bezier{{1, 1}}.p2 == math::point());
static_assert(math::quadratic_bezier(math::point(0, 0), math::point(1, 2), math::point(2, 0)).p2 == math::point(2, 0));
static_assert(math::quadratic_bezier{{0, 0}, {1, 2}, {2, 0}} == math::quadratic_bezier{.p0 = {0, 0}, .p1 = {1, 2}, .p2 = {2, 0}});
static_assert(math::quadratic_bezier() == math::quadratic_bezier{} && math::cubic_bezier() == math::cubic_bezier{});

// A constexpr method of a member stays one through the provider
static_assert(vec3(1, 2, 2).length_squared() == 9);
static_assert(MinVec(3, 4).length_squared() == 25);
static_assert(math::mat3::identity() == math::mat3());
static_assert(math::mat4::identity() == math::mat4());
static_assert(math::rect(0, 0, 10, 10).contains(math::rect(1, 1, 2, 2)));
static_assert(math::int_rect(0, 0, 10, 10).intersects(math::int_rect(9, 9, 5, 5)));

// lerp: one form over the family, a and b of one class
static_assert(std::same_as<decltype(math::lerp(vec2(), vec2(), 0.5f)), vec2>);
static_assert(std::same_as<decltype(math::lerp(vec3(), vec3(), 0.5f)), vec3>);
static_assert(std::same_as<decltype(math::lerp(vec4(), vec4(), 0.5f)), vec4>);
static_assert(std::same_as<decltype(math::lerp(MinVec(), MinVec(), 0.5f)), MinVec>);   // a program's vector
static_assert(std::same_as<decltype(math::lerp(math::point(), math::point(), 0.5f)), math::point>);   // its own overload
static_assert(Lerpable<vec2, vec2, double>);                 // t converted, as before
static_assert(!Lerpable<vec2, vec3, float>);                 // two classes
static_assert(!Lerpable<vec2, math::point, float>);          // a vector and a point: explicit conversions only
static_assert(!Lerpable<math::quaternion, math::quaternion, float>);   // slerp is its interpolation
static_assert(!Lerpable<LookAlikeVector, LookAlikeVector, float>);    // no line
static_assert(!Lerpable<LiarVector, LiarVector, float>);
static_assert(!Lerpable<ShortVector, ShortVector, float>);           // refused at the call by the contract
static_assert(Lerpable<ExplicitVector, ExplicitVector, float>);      // built by lerp's body as the contract asks, V{…}
static_assert(std::same_as<decltype(math::lerp(ExplicitVector(0, 0), ExplicitVector(0, 0), 0.5f)), ExplicitVector>);
static_assert(!Lerpable<DerivedVec, DerivedVec, float>);             // the line inherited, the contract not met
static_assert(noexcept(math::lerp(vec4(), vec4(), 0.5f)));
static_assert(noexcept(math::lerp(MinVec(), MinVec(), 0.5f)));

// The factorizations in the atomic protocol (RULES §4 "Shape of types",
// DESIGN 786 Q11)
static_assert(req::handle<math::lu> && req::handle<math::cholesky> && req::handle<math::qr> && req::handle<math::svd>);
static_assert(req::handle<math::eigen> && req::handle<math::eigen_symmetric>);

// ---------------------------------------------------------------- every operation of every family, through its form
TEST(MathFamilies_Tests, EveryDistributionThroughTheFamily) {
    math::random r(789);
    constexpr double E = std::numbers::e;
    auto near = [](double a, double b) { return std::abs(a - b) <= 1e-12 * std::max(1.0, std::abs(b)); };
    // the moments of each, from their formulas; the median where it has a
    // closed form; every draw finite and inside the support
    auto n = probe(math::normal(0, 1), r);
    EXPECT_TRUE(near(n.mean, 0) && near(n.variance, 1) && near(n.quantile, 0) && near(n.isf, 0) && std::isfinite(n.sample));
    auto ln = probe(math::lognormal(0, 1), r);
    EXPECT_TRUE(near(ln.mean, std::sqrt(E)) && near(ln.variance, (E - 1) * E) && near(ln.quantile, 1) && ln.sample > 0);
    auto u = probe(math::uniform(0, 2), r);
    EXPECT_TRUE(near(u.mean, 1) && near(u.variance, 1.0 / 3) && near(u.quantile, 1) && near(u.isf, 1));
    EXPECT_TRUE(u.sample >= 0 && u.sample < 2);
    auto ex = probe(math::exponential(2), r);
    EXPECT_TRUE(near(ex.mean, 0.5) && near(ex.variance, 0.25) && near(ex.quantile, std::numbers::ln2 / 2) && ex.sample >= 0);
    auto g = probe(math::gamma_dist(2, 1), r);
    EXPECT_TRUE(near(g.mean, 2) && near(g.variance, 2) && g.sample > 0 && near(g.quantile, g.isf));
    auto b = probe(math::beta_dist(2, 2), r);
    EXPECT_TRUE(near(b.mean, 0.5) && near(b.variance, 0.05) && near(b.quantile, 0.5) && b.sample > 0 && b.sample < 1);
    auto c = probe(math::chi_squared(4), r);
    EXPECT_TRUE(near(c.mean, 4) && near(c.variance, 8) && c.sample > 0);
    auto t = probe(math::student_t(5), r);
    EXPECT_TRUE(near(t.mean, 0) && near(t.variance, 5.0 / 3) && near(t.quantile, 0) && std::isfinite(t.sample));
    auto f = probe(math::fisher_f(5, 10), r);
    EXPECT_TRUE(near(f.mean, 10.0 / 8) && near(f.variance, 2.0 * 100 * 13 / (5.0 * 64 * 6)) && f.sample > 0);
    // the discrete ones: the least k with cdf(k) >= 1/2, with sf(k) <= 1/2
    // (binomial(10, 1/2): cdf(4) = 386/1024, cdf(5) = 638/1024; Poisson(3):
    // cdf(2) = 8.5 e^-3 = 0.423, cdf(3) = 13 e^-3 = 0.647)
    auto bi = probe(math::binomial(10, 0.5), r);
    EXPECT_TRUE(near(bi.mean, 5) && near(bi.variance, 2.5) && bi.quantile == 5 && bi.isf == 5 && bi.sample <= 10);
    auto p = probe(math::poisson(3), r);
    EXPECT_TRUE(near(p.mean, 3) && near(p.variance, 3) && p.quantile == 3 && p.isf == 3 && p.sample >= 0);
    // the program's: a coin
    auto coin = probe(MinDistribution(), r);
    EXPECT_TRUE(coin.mean == 0.5 && coin.variance == 0.25 && coin.quantile == 0 && coin.isf == 0);
    EXPECT_TRUE(coin.sample == 0 || coin.sample == 1);
}

TEST(MathFamilies_Tests, EveryVectorThroughTheFamily) {
    // a of length 5, 7 and 2, b the zero vector: a - b is a, the half's x
    // half of a's, lerp's x half of a's
    auto v2 = probe(vec2(3, 4), vec2());
    EXPECT_TRUE(v2.x == 3 && v2.y == 4 && v2.dot == 25 && v2.difference == 5 && v2.half == 1.5f && v2.length == 5);
    EXPECT_FLOAT_EQ(v2.normalized, 1);
    EXPECT_EQ(v2.lerp_x, 1.5f);
    auto v3 = probe(vec3(2, 3, 6), vec3());
    EXPECT_TRUE(v3.x == 2 && v3.y == 3 && v3.dot == 49 && v3.difference == 7 && v3.half == 1 && v3.length == 7);
    EXPECT_FLOAT_EQ(v3.normalized, 1);
    EXPECT_EQ(v3.lerp_x, 1);
    auto v4 = probe(vec4(1, 1, 1, 1), vec4());
    EXPECT_TRUE(v4.x == 1 && v4.y == 1 && v4.dot == 4 && v4.difference == 2 && v4.half == 0.5f && v4.length == 2);
    EXPECT_FLOAT_EQ(v4.normalized, 1);
    EXPECT_EQ(v4.lerp_x, 0.5f);
    // the program's vector: the provider's length and normalized over its
    // dot, - and /, lerp's body over its fields and its constructor
    auto m = probe(MinVec(3, 4), MinVec());
    EXPECT_TRUE(m.x == 3 && m.y == 4 && m.dot == 25 && m.difference == 5 && m.half == 1.5f && m.length == 5);
    EXPECT_FLOAT_EQ(m.normalized, 1);
    EXPECT_EQ(m.lerp_x, 1.5f);
    EXPECT_EQ(MinVec(3, 4).distance(MinVec(0, 0)), 5);
    EXPECT_EQ(MinVec(3, 4).normalized(), MinVec(0.6f, 0.8f));
    EXPECT_EQ(MinVec().normalized(), MinVec());   // a zero vector stays zero
    EXPECT_EQ(math::lerp(MinVec(0, 0), MinVec(2, 4), 0.5f), MinVec(1, 2));
    EXPECT_EQ(math::lerp(MinVec(1, 2), {3, 6}, 2.0f), MinVec(5, 10));   // braces take the other's class; t extrapolates
    // a vector whose constructor of its components is explicit: lerp's body
    // builds it as V{…}
    ExplicitVector e = math::lerp(ExplicitVector(0, 0), ExplicitVector(2, 4), 0.5f);
    EXPECT_TRUE(e.x == 1 && e.y == 2);
}

TEST(MathFamilies_Tests, EveryMatrixThroughTheFamily) {
    // m(0, 1) of each is 4 (column 1's first float)
    math::mat3 m3(vec3(1, 2, 3), vec3(4, 5, 6), vec3(7, 8, 9));
    auto a = probe(m3);
    EXPECT_TRUE(a.identity_neutral && a.product_transposes);
    EXPECT_EQ(a.transposed_1, 4);
    math::mat4 m4(vec4(1, 2, 3, 0), vec4(4, 5, 6, 0), vec4(7, 8, 9, 0), vec4(1, 1, 1, 1));
    auto b = probe(m4);
    EXPECT_TRUE(b.identity_neutral && b.product_transposes);
    EXPECT_EQ(b.transposed_1, 4);
    MinMat mm;
    mm.columns[0] = {1, 2};
    mm.columns[1] = {4, 5};
    auto c = probe(mm);
    EXPECT_TRUE(c.identity_neutral && c.product_transposes);
    EXPECT_EQ(c.transposed_1, 4);
}

TEST(MathFamilies_Tests, EveryRectangleThroughTheFamily) {
    auto a = probe(math::rect(0, 0, 10, 10), math::rect(1, 1, 2, 2));
    EXPECT_TRUE(!a.empty && a.right == 10 && a.bottom == 10 && a.contains && a.intersects && a.contains_itself);
    auto b = probe(math::rect(0, 0, 10, 10), math::rect(20, 20, 1, 1));
    EXPECT_TRUE(!b.contains && !b.intersects);
    auto c = probe(math::int_rect(0, 0, 10, 10), math::int_rect(9, 9, 5, 5));
    EXPECT_TRUE(!c.empty && c.right == 10 && c.bottom == 10 && !c.contains && c.intersects);
    auto d = probe(math::int_rect(INT32_MAX, 0, INT32_MAX, 1), math::int_rect(INT32_MAX, 0, 1, 1));   // 64-bit edges
    EXPECT_TRUE(d.right == 2.0 * INT32_MAX && d.contains && d.intersects);
    auto e = probe(math::rect(), math::rect());   // empty: inside nothing, meets nothing
    EXPECT_TRUE(e.empty && !e.contains && !e.intersects && !e.contains_itself);
    auto f = probe(MinRect{0, 0, 10, 10}, MinRect{9, 9, 5, 5});
    EXPECT_TRUE(!f.empty && f.right == 10 && f.bottom == 10 && !f.contains && f.intersects && f.contains_itself);
}

TEST(MathFamilies_Tests, EveryCurveThroughTheFamily) {
    // the quadratic (0, 0) (1, 2) (2, 0): at 1/2 (1, 1), the derivative there
    // 2·((p1 - p0) + (p2 - p1))/2 = (2, 0), bounds x 0..2, y 0..1
    math::quadratic_bezier q{{0, 0}, {1, 2}, {2, 0}};
    auto a = probe(q);
    EXPECT_EQ(a.start, math::point(0, 0));
    EXPECT_EQ(a.middle, math::point(1, 1));
    EXPECT_EQ(a.end, math::point(2, 0));
    EXPECT_EQ(a.tangent, math::point(2, 0));
    EXPECT_EQ(a.split_at, a.middle);
    EXPECT_FLOAT_EQ(a.bounds.x, 0);
    EXPECT_FLOAT_EQ(a.bounds.width, 2);
    EXPECT_FLOAT_EQ(a.bounds.height, 1);
    EXPECT_EQ(a.flat_front, a.start);
    EXPECT_EQ(a.flat_back, a.end);
    // the cubic (0, 0) (1, 2) (3, 2) (4, 0): at 1/2 (p0 + 3p1 + 3p2 + p3)/8 =
    // (2, 1.5), the derivative 3·((p1 - p0)/4 + (p2 - p1)/2 + (p3 - p2)/4) =
    // (4.5, 0), bounds x 0..4, y 0..1.5
    math::cubic_bezier c{{0, 0}, {1, 2}, {3, 2}, {4, 0}};
    auto b = probe(c);
    EXPECT_EQ(b.middle, math::point(2, 1.5f));
    EXPECT_EQ(b.end, math::point(4, 0));
    EXPECT_EQ(b.tangent, math::point(4.5f, 0));
    EXPECT_EQ(b.split_at, b.middle);
    EXPECT_FLOAT_EQ(b.bounds.width, 4);
    EXPECT_FLOAT_EQ(b.bounds.height, 1.5f);
    EXPECT_EQ(b.flat_front, b.start);
    EXPECT_EQ(b.flat_back, b.end);
    // the program's segment (0, 0) to (2, 2)
    auto s = probe(MinCurve{{0, 0}, {2, 2}});
    EXPECT_EQ(s.middle, math::point(1, 1));
    EXPECT_EQ(s.tangent, math::point(2, 2));
    EXPECT_EQ(s.split_at, s.middle);
    EXPECT_EQ(s.bounds, math::rect(0, 0, 2, 2));
    EXPECT_EQ(s.flat_front, math::point(0, 0));
    EXPECT_EQ(s.flat_back, math::point(2, 2));
}

TEST(MathFamilies_Tests, EveryEigenproblemThroughTheFamily) {
    // diag(2, 1): the symmetric one ascending, 1 then 2
    math::eigen_symmetric s(math::matrix{{2, 0}, {0, 1}});
    EXPECT_TRUE(converged(s));
    auto sv = values_of(s);
    ASSERT_EQ(sv.size(), 2u);
    EXPECT_NEAR(sv[0], 1, 1e-15);
    EXPECT_NEAR(sv[1], 2, 1e-15);
    EXPECT_EQ(vectors_of(s).rows(), 2u);
    // diag(2, 3): the general one, real eigenvalues in the Schur form's order
    math::eigen e(math::matrix{{2, 0}, {0, 3}});
    EXPECT_TRUE(converged(e));
    auto ev = values_of(e);
    ASSERT_EQ(ev.size(), 2u);
    double low = std::min(ev[0].real(), ev[1].real()), high = std::max(ev[0].real(), ev[1].real());
    EXPECT_NEAR(low, 2, 1e-15);
    EXPECT_NEAR(high, 3, 1e-15);
    EXPECT_EQ(ev[0].imag(), 0);
    EXPECT_EQ(vectors_of(e).extent(0), 2u);
    // the program's
    MinEigen m;
    EXPECT_TRUE(converged(m));
    EXPECT_EQ(values_of(m)[1], 2);
    EXPECT_EQ(vectors_of(m)[3], 1);
}

TEST(MathFamilies_Tests, EveryFactorizationThroughTheFamily) {
    vector<double> b{2, 4};
    auto check = [&](const auto& f) {
        auto x = solve_by(f, b);
        ASSERT_TRUE(x.has_value());
        ASSERT_EQ(x->size(), 2u);
        EXPECT_NEAR((*x)[0], 1, 1e-14);
        EXPECT_NEAR((*x)[1], 1, 1e-14);
    };
    math::matrix a = diagonal_2_4();
    check(math::lu(a));
    check(math::cholesky(a));
    check(math::qr(a));
    check(math::qr(a, true));
    check(math::svd(a));
    // the program's: diag(2, 4)
    check(MinSolver());
    const double with_nan[] = {1, std::numeric_limits<double>::quiet_NaN()};
    auto refused = solve_by(MinSolver(), with_nan);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), math::errc::not_finite);
    EXPECT_TRUE(refused.error() == math::error(math::errc::not_finite));
    // a refusal through the family: a singular LU
    auto singular = solve_by(math::lu(math::matrix{{1, 1}, {1, 1}}), b);
    ASSERT_FALSE(singular.has_value());
    EXPECT_EQ(singular.error().code(), math::errc::singular);
}

TEST(MathFamilies_Tests, EveryAccumulatorThroughTheFamily) {
    math::summary a, b;
    a.add(1);
    a.add(2);
    b.add(3);
    merge_into(a, b);
    EXPECT_EQ(count_of(a), 3u);
    EXPECT_EQ(a.mean(), 2);
    math::paired_summary pa, pb;
    pa.add(1, 2);
    pb.add(2, 4);
    pb.add(3, 6);
    merge_into(pa, pb);
    EXPECT_EQ(count_of(pa), 3u);
    math::t_digest ta, tb;
    for (int i = 0; i < 10; ++i) {
        ta.add(i);
        tb.add(i + 10);
    }
    merge_into(ta, tb);
    EXPECT_EQ(count_of(ta), 20u);
    vector<double> bounds{1, 2};
    math::histogram ha(bounds), hb(bounds);
    ha.add(0.5);
    hb.add(1.5);
    hb.add(9);
    merge_into(ha, hb);
    EXPECT_EQ(count_of(ha), 3u);
    // the same object on both sides: as if its values were added twice
    merge_into(a, a);
    EXPECT_EQ(count_of(a), 6u);
    // the program's
    MinAccumulator ma, mb;
    ma.add(1);
    mb.add(2);
    mb.add(3);
    merge_into(ma, mb);
    EXPECT_EQ(count_of(ma), 3u);
    EXPECT_EQ(ma.sum, 6);
    // empty into empty
    math::summary e1, e2;
    merge_into(e1, e2);
    EXPECT_EQ(count_of(e1), 0u);
}

// ---------------------------------------------------------------- the methods the providers carry
TEST(MathFamilies_Tests, TheVectorsMethodsGiveWhatTheClassesBodiesGave) {
    std::mt19937 rng(653);
    std::uniform_real_distribution<float> d(-1e3f, 1e3f);
    for (int i = 0; i < 4000; ++i) {
        vec2 a2(d(rng), d(rng)), b2(d(rng), d(rng));
        vec3 a3(d(rng), d(rng), d(rng)), b3(d(rng), d(rng), d(rng));
        vec4 a4(d(rng), d(rng), d(rng), d(rng)), b4(d(rng), d(rng), d(rng), d(rng));
        ASSERT_TRUE(same(a2.length_squared(), a2.dot(a2)) && same(a3.length_squared(), a3.dot(a3)) && same(a4.length_squared(), a4.dot(a4)));
        ASSERT_TRUE(same(a2.length(), old_length(a2)) && same(a3.length(), old_length(a3)) && same(a4.length(), old_length(a4)));
        ASSERT_TRUE(same(a2.distance(b2), old_distance(a2, b2)) && same(a3.distance(b3), old_distance(a3, b3))
                    && same(a4.distance(b4), old_distance(a4, b4)));
        ASSERT_TRUE(same(a2.normalized(), old_normalized(a2)) && same(a3.normalized(), old_normalized(a3))
                    && same(a4.normalized(), old_normalized(a4)));
    }
}

TEST(MathFamilies_Tests, TheVectorsMethodsAtTheirEdges) {
    constexpr float Inf = std::numeric_limits<float>::infinity();
    constexpr float Max = std::numeric_limits<float>::max();
    constexpr float Tiny = std::numeric_limits<float>::denorm_min();
    const float nan = std::nanf("");
    // a zero vector (the default one) normalized stays zero; one of a
    // length that overflows, or of NaN, gives what the old bodies gave
    for (vec3 v : {vec3(), vec3(Tiny, 0, 0), vec3(Max, Max, 0), vec3(Inf, 0, 0), vec3(nan, 1, 1), vec3(-0.0f, 0, 0)}) {
        EXPECT_TRUE(same(v.length(), old_length(v)));
        EXPECT_TRUE(same(v.normalized(), old_normalized(v)));
        EXPECT_TRUE(same(v.distance(v), old_distance(v, v)));
    }
    EXPECT_TRUE(same(vec2().normalized(), vec2()));
    EXPECT_EQ(vec4(Max, Max, Max, Max).length(), Inf);   // the square overflows, as before
    EXPECT_EQ(vec2(3, 4).normalized(), vec2(0.6f, 0.8f));
    // the argument the object itself
    vec4 v(1, 2, 3, 4);
    EXPECT_EQ(v.distance(v), 0);
}

TEST(MathFamilies_Tests, TheMatricesIdentityAndData) {
    EXPECT_EQ(math::mat3::identity(), math::mat3());
    EXPECT_EQ(math::mat4::identity(), math::mat4());
    math::mat4 m = math::mat4::translation({1, 2, 3});
    EXPECT_EQ(m.data(), &m.columns[0].x);
    EXPECT_EQ(m.data()[12], 1);
    EXPECT_EQ(m.data()[14], 3);
    math::mat3 n(vec3(1, 2, 3), vec3(4, 5, 6), vec3(7, 8, 9));
    EXPECT_EQ(n.data(), &n.columns[0].x);
    EXPECT_EQ(n.data()[8], 9);
    EXPECT_EQ(n.data()[3], 4);
}

TEST(MathFamilies_Tests, TheRectanglesQuestionsGiveWhatTheClassesBodiesGave) {
    // every pair over a grid of small rectangles, empty and inverted ones
    // among them, then the limits of int32_t, whose edges are 64-bit
    std::vector<math::int_rect> ints;
    for (int32_t x = -2; x <= 2; ++x) {
        for (int32_t w = -1; w <= 3; ++w) {
            for (int32_t y : {-1, 0, 2}) {
                for (int32_t h : {0, 1, 3}) {
                    ints.emplace_back(x, y, w, h);
                }
            }
        }
    }
    for (int32_t e : {INT32_MIN, INT32_MIN + 1, INT32_MAX - 1, INT32_MAX}) {
        ints.emplace_back(e, e, INT32_MAX, INT32_MAX);
        ints.emplace_back(e, 0, 1, 1);
        ints.emplace_back(0, e, INT32_MAX, 2);
    }
    size_t meet = 0, inside = 0;
    for (const auto& a : ints) {
        for (const auto& b : ints) {
            ASSERT_EQ(a.contains(b), old_contains(a, b));
            ASSERT_EQ(a.intersects(b), old_intersects(a, b));
            meet += a.intersects(b);
            inside += a.contains(b);
        }
    }
    EXPECT_GT(meet, 0u);   // both answers taken
    EXPECT_GT(inside, 0u);
    const float nan = std::nanf("");
    constexpr float Inf = std::numeric_limits<float>::infinity();
    std::vector<math::rect> floats;
    for (float x : {-1.5f, 0.0f, 0.5f, 2.0f}) {
        for (float w : {-1.0f, 0.0f, 0.25f, 2.0f, nan, Inf}) {
            for (float y : {0.0f, 1.0f}) {
                for (float h : {0.0f, 1.0f, 3.0f}) {
                    floats.emplace_back(x, y, w, h);
                }
            }
        }
    }
    for (const auto& a : floats) {
        for (const auto& b : floats) {
            ASSERT_EQ(a.contains(b), old_contains(a, b));
            ASSERT_EQ(a.intersects(b), old_intersects(a, b));
        }
    }
    // the overload of a point stays beside the provider's of a rectangle
    EXPECT_TRUE(math::rect(0, 0, 2, 2).contains(math::point(1, 1)));
    EXPECT_FALSE(math::rect(0, 0, 2, 2).contains(math::point(2, 1)));
    EXPECT_TRUE(math::int_rect(0, 0, 2, 2).contains(math::int_point(1, 1)));
    EXPECT_TRUE(math::rect(0, 0, 2, 2).contains({1, 1}));   // a braced point, as before
    // the same object on both sides
    math::int_rect r(1, 1, 3, 3);
    EXPECT_TRUE(r.contains(r));
    EXPECT_TRUE(r.intersects(r));
    math::int_rect empty;
    EXPECT_FALSE(empty.contains(empty));
    EXPECT_FALSE(empty.intersects(empty));
}

TEST(MathFamilies_Tests, TheCurvesConstructors) {
    math::quadratic_bezier q;
    EXPECT_EQ(q, math::quadratic_bezier({0, 0}, {0, 0}, {0, 0}));
    math::cubic_bezier c{};
    EXPECT_EQ(c.p3, math::point());
    math::cubic_bezier d{{0, 0}, {1, 2}, {3, 2}, {4, 0}};
    EXPECT_EQ(d.p2, math::point(3, 2));
    math::quadratic_bezier e = {{0, 0}, {1, 1}, {2, 0}};
    EXPECT_EQ(e.p2, math::point(2, 0));
    auto [left, right] = d.split(0.5f);
    EXPECT_EQ(left.p0, d.p0);
    EXPECT_EQ(right.p3, d.p3);
    EXPECT_EQ(left.p3, right.p0);
    EXPECT_EQ(e.to_cubic().p3, e.p2);
    EXPECT_NE(d, math::cubic_bezier());
    // designated, in part: the points not named at the origin
    math::cubic_bezier f{.p0 = {1, 1}, .p3 = {5, 1}};
    EXPECT_EQ(f.p1, math::point());
    EXPECT_EQ(f.at(0), math::point(1, 1));
    math::quadratic_bezier g{.p0 = {0, 0}, .p1 = {1, 2}, .p2 = {2, 0}};
    EXPECT_EQ(g.at(0.5f), math::point(1, 1));
}

// ---------------------------------------------------------------- the input over a family: lerp of any vector
TEST(MathFamilies_Tests, LerpOfAnyVectorIsWhatTheOverloadsGave) {
    std::mt19937 rng(6530);
    std::uniform_real_distribution<float> d(-1e4f, 1e4f);
    std::uniform_real_distribution<float> t(-2, 3);
    for (int i = 0; i < 4000; ++i) {
        float u = i % 7 == 0 ? 0.0f : i % 7 == 1 ? 1.0f : t(rng);
        vec2 a2(d(rng), d(rng)), b2(d(rng), d(rng));
        vec3 a3(d(rng), d(rng), d(rng)), b3(d(rng), d(rng), d(rng));
        vec4 a4(d(rng), d(rng), d(rng), d(rng)), b4(d(rng), d(rng), d(rng), d(rng));
        ASSERT_TRUE(same(math::lerp(a2, b2, u), old_lerp(a2, b2, u)));
        ASSERT_TRUE(same(math::lerp(a3, b3, u), old_lerp(a3, b3, u)));
        ASSERT_TRUE(same(math::lerp(a4, b4, u), old_lerp(a4, b4, u)));
        MinVec m = math::lerp(MinVec(a2.x, a2.y), MinVec(b2.x, b2.y), u);   // the program's: the same arithmetic
        ASSERT_TRUE(same(vec2(m.x, m.y), old_lerp(a2, b2, u)));
    }
}

TEST(MathFamilies_Tests, LerpOfAVectorAtItsEdges) {
    const float nan = std::nanf("");
    constexpr float Inf = std::numeric_limits<float>::infinity();
    vec4 a(0.1f, -3, 1e30f, 7);
    vec4 b(0.7f, 5, -1e30f, 7);
    // exactly a at 0 and b at 1, std::lerp's promises, per component
    EXPECT_TRUE(same(math::lerp(a, b, 0.0f), a));
    EXPECT_TRUE(same(math::lerp(a, b, 1.0f), b));
    // outside [0, 1] it extrapolates
    EXPECT_TRUE(same(math::lerp(vec2(1, 2), vec2(3, 6), 2.0f), vec2(5, 10)));
    EXPECT_TRUE(same(math::lerp(vec2(1, 2), vec2(3, 6), -1.0f), vec2(-1, -2)));
    // the defaults, the same object on both sides
    EXPECT_TRUE(same(math::lerp(vec3(), vec3(), 0.5f), vec3()));
    EXPECT_TRUE(same(math::lerp(a, a, 0.25f), old_lerp(a, a, 0.25f)));
    // NaN and infinity as std::lerp carries them
    EXPECT_TRUE(same(math::lerp(a, b, nan), old_lerp(a, b, nan)));
    EXPECT_TRUE(same(math::lerp(vec2(Inf, 0), vec2(Inf, 1), 0.5f), old_lerp(vec2(Inf, 0), vec2(Inf, 1), 0.5f)));
    EXPECT_TRUE(same(math::lerp(vec2(0, 0), vec2(1, 1), Inf), old_lerp(vec2(0, 0), vec2(1, 1), Inf)));
    // an operand in braces takes the other's class, a double t converts
    EXPECT_EQ(math::lerp(vec2(0, 0), {2, 4}, 0.5f), vec2(1, 2));
    EXPECT_EQ(math::lerp({0, 0, 0}, vec3(2, 4, 6), 0.5f), vec3(1, 2, 3));
    EXPECT_EQ(math::lerp(vec2(0, 0), vec2(2, 4), 0.5), vec2(1, 2));
}

// ---------------------------------------------------------------- the factorizations as handles
TEST(MathFamilies_Tests, AFactorizationIsAHandleOfTheAtomicProtocol) {
    math::lu two(diagonal_2_4());
    math::lu three(math::matrix{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}});
    atomic<math::lu> shared(two);
    EXPECT_EQ(shared.load().size(), 2u);
    shared.store(three);
    EXPECT_EQ(shared.load().size(), 3u);
    math::lu expected = two;   // not what is there: the exchange fails and loads three
    EXPECT_FALSE(shared.compare_exchange_strong(expected, two));
    EXPECT_EQ(expected.size(), 3u);
    EXPECT_TRUE(shared.compare_exchange_strong(expected, two));
    EXPECT_EQ(shared.load().size(), 2u);
    // a copy shares the state: the one loaded solves as the one stored
    auto x = solve_by(shared.load(), vector<double>{2, 4});
    ASSERT_TRUE(x.has_value());
    EXPECT_NEAR((*x)[1], 1, 1e-15);
    math::svd s(diagonal_2_4());
    math::svd slot(math::matrix{{1}});
    atomic_ref<math::svd> ref(slot);
    ref.store(s);
    EXPECT_EQ(slot.singular_values().size(), 2u);
    math::svd previous = ref.exchange(math::svd(math::matrix{{3}}));
    EXPECT_EQ(previous.singular_values().size(), 2u);
    EXPECT_EQ(slot.singular_values()[0], 3);
}
