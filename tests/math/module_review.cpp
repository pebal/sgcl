//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the module review of math, time and hash found in math (DESIGN 1015):
// graph::add linear for a node of many successors (D1) and its two forms, a
// span and a list in braces (the owner's decision); math::error, the code and
// the sentence of every failure of the twenty functions that returned a
// string (D3); math::complex (D4); the operators of matrices and of views
// found by argument-dependent lookup without names added to sgcl (D5);
// money::allocate over a span or a list in braces (D6); graph,
// topological_sorter and fft in the handle protocol with == (D7); node names
// escaped in cycle_error's message and done()'s exception (D8); a
// histogram merged with itself (the review's doubtful note).
#include <sgcl/core/atomic.h>
#include <sgcl/math/math.h>
#include <src/math/graph_state.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>

#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
    namespace math = sgcl::math;
    using math::errc;
    using math::matrix;
    using sgcl::string;

    std::string s(const string& v) {
        return std::string(v.data(), v.size());
    }

    string name(const char* prefix, size_t i) {
        return string(std::string(prefix) + std::to_string(i));
    }

    uint64_t steps_of(math::graph& g) {
        return sgcl::detail::HandleWord::word(g)->steps;
    }

    // The steps of adding n successors to one node, and n predecessors to one
    // node, one edge a call (each edge named twice: the second time found)
    uint64_t hub_steps(size_t n) {
        math::graph g;
        vector<string> names;
        for (size_t i = 0; i < n; ++i) {
            names.push_back(name("t", i));
        }
        for (int round = 0; round < 2; ++round) {
            for (size_t i = 0; i < n; ++i) {
                g.add(names[i], {string("hub")});
                g.add(string("sink"), {names[i]});
            }
        }
        return steps_of(g);
    }

    template<class T>
    errc code_of(const sgcl::expected<T, math::error>& r) {
        EXPECT_FALSE(r.has_value());
        return r.has_value() ? errc{} : r.error().code();
    }

    template<class T>
    std::string sentence_of(const sgcl::expected<T, math::error>& r) {
        return r.has_value() ? std::string() : s(r.error().message());
    }

    double nan_of(double) {
        return std::numeric_limits<double>::quiet_NaN();
    }
}

// ---- D1: a node of n successors costs O(n), not O(n²)

TEST(MathModuleReview_Tests, AHubsEdgesAreFoundThroughAnIndex) {
    const uint64_t n = hub_steps(2000), n4 = hub_steps(8000);
    // linear: 4n edges take about 4 times the steps; the old code scanned
    // the hub's successors for every edge, 16 times (O(n²): counted as
    // these steps, n(n - 1)/2 + n² + 2n = 6.0e6 at n = 2000, 9.6e7 at 4n)
    EXPECT_LE(double(n4) / double(n), 4.5) << n << " " << n4;
    EXPECT_LE(n4, 8u * 8000u) << n4;
}

// The index grows with the hub's edges and no faster: per node named under
// one hub, its name, its entry in the names' index, its two lists and the
// hub's successor (4 B), and the index's slot (8 B, at most half full,
// doubled: 16 to 32 B a key while it grows); managed memory is counted in
// Debug builds, so this runs there
TEST(GraphMemory, AHubsIndexCostsItsEdges) {
    auto names = [](size_t n) {
        vector<string> out;
        for (size_t i = 0; i < n; ++i) {
            out.push_back(name("t", i));
        }
        return out;
    };
    auto hub = [](const vector<string>& v) {
        math::graph g;
        for (const auto& n : v) {
            g.add(n, {string("hub")});
        }
        return g.size();
    };
    // measured 337 B a node (Debug, n = 4096 and 4n); the bound a third
    // above it: the lists' doublings and the index's growth land at
    // different n
    EXPECT_MEMORY_LINEAR(names, hub, memory_linearity::Options{.n = 4096, .factor = 4, .peak_per_unit = 450, .allocated_per_unit = 450});
}

TEST(MathModuleReview_Tests, TheIndexKeepsTheEdgesAndTheirOrder) {
    // past 16 successors, an edge named again is not added, and the
    // successors keep the order they were first named in
    std::mt19937 rng(7);
    math::graph g;
    std::vector<std::string> expected;
    std::vector<bool> seen(100, false);
    for (int k = 0; k < 2000; ++k) {
        const size_t i = rng() % 100;
        g.add(name("s", i), {string("hub")});
        if (!seen[i]) {
            seen[i] = true;
            expected.push_back("s" + std::to_string(i));
        }
    }
    auto succ = g.successors("hub");
    ASSERT_EQ(succ.size(), expected.size());
    for (size_t i = 0; i < succ.size(); ++i) {
        EXPECT_EQ(s(succ[i]), expected[i]);
        auto pred = g.predecessors(succ[i]);
        ASSERT_EQ(pred.size(), 1u);
        EXPECT_EQ(s(pred[0]), "hub");
    }
    // a clone keeps the index: an edge named again in it is not added either
    auto c = g.clone();
    c.add(string("s0"), {string("hub")});
    EXPECT_EQ(c.successors("hub").size(), expected.size());
}

// ---- the owner's decision (DESIGN 1021 point 5): add takes a span, and a list in braces

static_assert(requires(math::graph& g, const vector<string>& v) { g.add(string("a"), v); });
static_assert(requires(math::graph& g, const std::array<string, 2>& v) { g.add(string("a"), v); });
static_assert(requires(math::graph& g, const sgcl::slice<const string>& v) { g.add(string("a"), v); });
static_assert(requires(math::graph& g) { g.add("a", {"b", "c"}); });
static_assert(requires(math::graph& g) { g.add("a", {}); });
static_assert(requires(math::graph& g) { g.add("a"); });
namespace {
    // the negative checks through a concept: a requires-expression outside a
    // template may not hold an invalid expression ([expr.prim.req]/5)
    template<class V>
    concept AddsFrom = requires(math::graph& g, const V& v) { g.add(string("a"), v); };
}
static_assert(AddsFrom<vector<string>>);
static_assert(!AddsFrom<std::vector<std::string>>);   // not strings of the library
static_assert(!AddsFrom<vector<int>>);

TEST(MathModuleReview_Tests, AddTakesASpanAndAListInBraces) {
    math::graph g;
    g.add("app", {});                     // an empty list: the node alone
    EXPECT_EQ(g.size(), 1u);
    EXPECT_TRUE(g.predecessors("app").empty());
    g.add("app", {"db"});                 // one name
    vector<string> v;
    v.push_back(string("cache"));
    v.push_back(string("db"));            // named again: not twice
    g.add(string("app"), v);
    std::array<string, 2> a = {string("config"), string("config")};   // a name repeated in one list
    g.add(string("db"), a);
    auto p = g.predecessors("app");
    ASSERT_EQ(p.size(), 2u);
    EXPECT_EQ(s(p[0]), "db");
    EXPECT_EQ(s(p[1]), "cache");
    ASSERT_EQ(g.predecessors("db").size(), 1u);
    auto o = g.order();
    ASSERT_TRUE(o.has_value());
    EXPECT_EQ(o->size(), 4u);
    // the node among its own predecessors: an edge to itself, a cycle of one
    math::graph self;
    self.add("x", {"y", "x"});
    EXPECT_EQ(self.size(), 2u);
    auto c = self.order();
    ASSERT_FALSE(c.has_value());
    ASSERT_EQ(c.error().cycle.size(), 1u);
    EXPECT_EQ(s(c.error().cycle[0]), "x");
    EXPECT_EQ(s(c.error().message()), "math: the graph has a cycle: x -> x");
    // aliasing: the list is the graph's own nodes
    math::graph h;
    h.add("a", {"b", "c"});
    auto nodes = h.nodes();
    h.add("d", nodes);
    EXPECT_EQ(h.predecessors("d").size(), 3u);
}

// ---- D8: names escaped in the messages

TEST(MathModuleReview_Tests, NamesAreEscapedInTheMessages) {
    const std::string bad = "x\n\x1b[31m\xff";
    math::graph g;
    g.add(string(bad), {string(bad)});
    auto o = g.order();
    ASSERT_FALSE(o.has_value());
    EXPECT_EQ(s(o.error().message()), "math: the graph has a cycle: x\\x0A\\x1B[31m\\xFF -> x\\x0A\\x1B[31m\\xFF");
    math::graph ok;
    ok.add(string("a"));
    auto t = math::topological_sorter::of(ok);
    ASSERT_TRUE(t.has_value());
    try {
        t->done(bad);
        FAIL() << "done() of a node not in the graph";
    } catch (const std::invalid_argument& e) {
        EXPECT_EQ(std::string(e.what()), "sgcl::math::topological_sorter::done: x\\x0A\\x1B[31m\\xFF is not a node of the graph");
    }
}

// ---- D7: the handles of math in the atomic protocol, == by their state

static_assert(sgcl::req::handle<math::graph>);
static_assert(sgcl::req::handle<math::topological_sorter>);
static_assert(sgcl::req::handle<math::fft>);

TEST(MathModuleReview_Tests, GraphSorterAndFftAreHandles) {
    math::graph g;
    g.add("a", {"b"});
    math::graph same = g;
    EXPECT_TRUE(same == g);
    EXPECT_FALSE(g.clone() == g);
    sgcl::atomic<math::graph> ag(g);
    EXPECT_TRUE(ag.load() == g);
    ag.store(g.clone());
    EXPECT_FALSE(ag.load() == g);
    math::graph moved = std::move(same);   // a move copies the word: the same graph
    EXPECT_TRUE(moved == g && same == g);

    auto t = math::topological_sorter::of(g);
    ASSERT_TRUE(t.has_value());
    math::topological_sorter u = *t;
    EXPECT_TRUE(u == *t);
    EXPECT_FALSE(*math::topological_sorter::of(g) == *t);
    sgcl::atomic<math::topological_sorter> at(*t);
    EXPECT_TRUE(at.load() == u);

    math::fft f(8), f2(8);
    math::fft f3 = f;
    EXPECT_TRUE(f3 == f);
    EXPECT_FALSE(f2 == f);   // a plan of its own
    sgcl::atomic<math::fft> af(f);
    EXPECT_TRUE(af.exchange(f2) == f);
    EXPECT_TRUE(af.load() == f2);
}

// ---- D3: math::error

static_assert(sgcl::req::declares<math::error, sgcl::family::error>);
static_assert(sizeof(math::error) == 16 && std::is_trivially_copyable_v<math::error>);
static_assert(!std::is_constructible_v<math::error, errc, const char*>);   // the library's sentences alone
static_assert(std::is_nothrow_constructible_v<math::error, errc>);          // a program's, the code's own sentence (Q3)
static_assert(!std::is_convertible_v<errc, math::error>);                   // explicit
static_assert(math::error(errc::singular).code() == errc::singular);        // constexpr
static_assert(std::is_same_v<decltype(std::declval<math::error>().code()), errc>);
static_assert(noexcept(std::declval<math::error>().code()));
static_assert(std::is_same_v<decltype(math::lu(matrix()).solve(std::declval<sgcl::span<const double>>())),
                             sgcl::expected<sgcl::vector<double>, math::error>>);
static_assert(std::is_same_v<decltype(math::find_root({}, 0, 1)), sgcl::expected<double, math::error>>);
static_assert(std::is_same_v<decltype(math::integrate({}, 0, 1)), sgcl::expected<math::integral, math::error>>);

namespace {
    struct ProgramError {   // the same methods, no declaration: not of the family
        string message() const {
            return string("x");
        }
    };
}
static_assert(!sgcl::req::declares<ProgramError, sgcl::family::error>);
static_assert(!sgcl::req::declares<errc, sgcl::family::error>);

// Q3: a program's error, made from its code: each code's own sentence; == a
// program's error of the same code, unequal to the library's of the same
// code (its sentence names its function), the code then equal
TEST(MathModuleReview_Tests, AProgramMakesAnErrorFromItsCode) {
    const std::pair<errc, const char*> sentences[] = {
        {errc::singular, "math: the matrix is singular"},
        {errc::not_positive_definite, "math: the matrix is not positive definite"},
        {errc::rank_deficient, "math: the matrix is rank-deficient"},
        {errc::no_convergence, "math: the iteration did not converge"},
        {errc::not_finite, "math: a value is not finite (NaN or infinity)"},
        {errc::no_sign_change, "math: the function has the same sign at both ends of the interval"},
        {errc::limit_reached, "math: a limit of the options was reached"},
        {errc::zero_derivative, "math: the derivative is zero"},
        {errc::infinite_bound, "math: a bound is infinite"},
    };
    for (const auto& [code, sentence] : sentences) {
        const math::error e(code);
        EXPECT_EQ(e.code(), code);
        EXPECT_EQ(std::string(e.message().as_string_view()), sentence);
        EXPECT_TRUE(e == math::error(code));
    }
    // a value outside the enumerators: a defined sentence, its code kept
    for (unsigned v : {0u, 10u, 200u, 255u}) {
        const math::error e(static_cast<errc>(v));
        EXPECT_EQ(unsigned(e.code()), v);
        EXPECT_EQ(std::string(e.message().as_string_view()), "math: an error of an unknown code");
    }
    // the library's error of the same code says more: unequal, the code equal
    auto library = math::lu(matrix{{1, 1}, {1, 1}}).solve(vector<double>{1, 2});
    ASSERT_FALSE(library.has_value());
    EXPECT_FALSE(library.error() == math::error(errc::singular));
    EXPECT_EQ(library.error().code(), math::error(errc::singular).code());
}

TEST(MathModuleReview_Tests, TheLinearAlgebrasFailuresByTheirCodes) {
    const matrix singular{{1, 2}, {2, 4}};
    const matrix indefinite{{1, 2}, {2, 1}};
    const vector<double> b{1, 2};
    math::lu lu(singular);
    EXPECT_EQ(code_of(lu.solve(b)), errc::singular);
    EXPECT_EQ(sentence_of(lu.solve(b)), "lu::solve: the matrix is singular");
    EXPECT_EQ(code_of(lu.solve(singular)), errc::singular);
    EXPECT_EQ(code_of(lu.inverse()), errc::singular);
    EXPECT_EQ(sentence_of(lu.inverse()), "lu::inverse: the matrix is singular");
    EXPECT_EQ(code_of(math::solve(singular, b)), errc::singular);
    EXPECT_EQ(code_of(math::inverse(singular)), errc::singular);
    math::cholesky ch(indefinite);
    EXPECT_EQ(code_of(ch.solve(b)), errc::not_positive_definite);
    EXPECT_EQ(code_of(ch.solve(indefinite)), errc::not_positive_definite);
    EXPECT_EQ(sentence_of(ch.solve(b)), "cholesky::solve: the matrix is not positive definite");
    math::qr q(singular);
    EXPECT_EQ(code_of(q.solve(b)), errc::rank_deficient);
    const matrix with_nan{{1, std::nan("")}, {2, 4}};
    math::svd sv(with_nan);
    ASSERT_FALSE(sv.ok());
    EXPECT_EQ(code_of(sv.pinv()), errc::not_finite);
    EXPECT_EQ(code_of(sv.solve(b)), errc::not_finite);
    EXPECT_EQ(sentence_of(sv.solve(b)), "svd::solve: a NaN or an infinity in the matrix");
    EXPECT_EQ(code_of(math::rank(with_nan)), errc::not_finite);
    EXPECT_EQ(code_of(math::least_squares(with_nan, b)), errc::not_finite);
    // two errors compare by the code and the sentence
    EXPECT_TRUE(lu.solve(b).error() == math::solve(singular, b).error());
    EXPECT_FALSE(lu.solve(b).error() == lu.inverse().error());
}

// R4 of the review: one cause, one code. A NaN or an infinity in the matrix
// is errc::not_finite on every path of an SVD (rank, svd::solve, svd::pinv,
// least_squares, square, tall and wide); on 6adc23e99 rank said not_finite and
// the other three no_convergence, the code of the iteration's cap
TEST(MathModuleReview_Tests, ANonFiniteMatrixIsNotFiniteOnEveryPath) {
    const double nan = std::nan("");
    const double inf = std::numeric_limits<double>::infinity();
    struct Case {
        matrix a;
        vector<double> b;
    };
    const Case cases[] = {
        {matrix{{1, 2}, {3, nan}}, vector<double>{1, 1}},              // the review's matrix
        {matrix{{1, 2}, {3, inf}}, vector<double>{1, 1}},
        {matrix{{1, 2}, {3, 4}, {5, nan}}, vector<double>{1, 1, 1}},   // tall: least_squares tries QR first
        {matrix{{nan, 2}, {3, 4}, {5, 6}}, vector<double>{1, 1, 1}},
        {matrix{{1, 2, -inf}, {4, 5, 6}}, vector<double>{1, 1}},       // wide
    };
    for (const auto& [a, b] : cases) {
        SCOPED_TRACE(std::to_string(a.rows()) + "x" + std::to_string(a.columns()));
        EXPECT_EQ(code_of(math::rank(a)), errc::not_finite);
        EXPECT_EQ(sentence_of(math::rank(a)), "rank: the SVD is not ok (a NaN or an infinity in the matrix)");
        const math::svd sv(a);
        EXPECT_FALSE(sv.ok());
        EXPECT_EQ(code_of(sv.solve(b)), errc::not_finite);
        EXPECT_EQ(sentence_of(sv.solve(b)), "svd::solve: a NaN or an infinity in the matrix");
        EXPECT_EQ(code_of(sv.pinv()), errc::not_finite);
        EXPECT_EQ(sentence_of(sv.pinv()), "svd::pinv: a NaN or an infinity in the matrix");
        EXPECT_EQ(code_of(math::least_squares(a, b)), errc::not_finite);
    }
}

TEST(MathModuleReview_Tests, TheQuadraturesFailuresByTheirCodes) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto one = [](double) { return 1.0; };
    EXPECT_EQ(code_of(math::integrate(one, nan, 1)), errc::not_finite);
    EXPECT_EQ(code_of(math::integrate(nan_of, 0, 1)), errc::not_finite);
    EXPECT_EQ(sentence_of(math::integrate(nan_of, 0, 1)), "integrate: the function gave NaN or infinity");
    auto wild = [](double x) { return std::sin(1 / x) / x; };
    EXPECT_EQ(code_of(math::integrate(wild, 0, 1, {.abs_tolerance = 0, .rel_tolerance = 0, .max_intervals = 10})), errc::limit_reached);
    // a step on an interval of two ulps: bisected until it cannot be
    const double lo = 1.0, hi = std::nextafter(std::nextafter(1.0, 2.0), 2.0);
    auto step = [lo](double x) { return x > lo ? 1.0 : 0.0; };
    EXPECT_EQ(code_of(math::integrate(step, lo, hi, {.abs_tolerance = 0, .rel_tolerance = 0})), errc::no_convergence);
    EXPECT_EQ(code_of(math::integrate_singular(one, nan, 1)), errc::not_finite);
    EXPECT_EQ(code_of(math::integrate_singular(one, 0, std::numeric_limits<double>::infinity())), errc::infinite_bound);
    EXPECT_EQ(code_of(math::integrate_singular(nan_of, 0, 1)), errc::not_finite);
    auto half = [](double x) { return x < 0.3 ? 0.0 : 1.0; };
    EXPECT_EQ(code_of(math::integrate_singular(half, 0, 1, {.abs_tolerance = 0, .rel_tolerance = 0})), errc::no_convergence);
}

TEST(MathModuleReview_Tests, TheOdesFailuresByTheirCodes) {
    const vector<double> y0{1};
    const vector<double> times{0, 10};
    auto decay = [](double, sgcl::span<const double> y, sgcl::span<double> dy) { dy[0] = -y[0]; };
    auto broken = [](double, sgcl::span<const double>, sgcl::span<double> dy) { dy[0] = std::nan(""); };
    EXPECT_EQ(code_of(math::solve_ode(broken, y0, times)), errc::not_finite);
    EXPECT_EQ(code_of(math::solve_ode(decay, y0, times, {.max_steps = 1})), errc::limit_reached);
    EXPECT_EQ(sentence_of(math::solve_ode(decay, y0, times, {.max_steps = 1})), "solve_ode: max_steps reached");
    // y' = 1/(1 - t)^2, singular at t = 1: the step falls below the precision of t
    auto pole = [](double t, sgcl::span<const double>, sgcl::span<double> dy) { dy[0] = 1 / ((1 - t) * (1 - t)); };
    EXPECT_EQ(code_of(math::solve_ode(pole, y0, vector<double>{0, 2})), errc::no_convergence);
}

TEST(MathModuleReview_Tests, TheSolversFailuresByTheirCodes) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto cubic = [](double x) { return x * x * x - 2; };
    auto square = [](double x) { return x * x + 1; };
    auto twice = [](double x) { return 2 * x; };
    EXPECT_EQ(code_of(math::find_root(nan_of, 0, 2)), errc::not_finite);
    EXPECT_EQ(code_of(math::find_root(square, 0, 2)), errc::no_sign_change);
    EXPECT_EQ(sentence_of(math::find_root(square, 0, 2)), "find_root: f(a) and f(b) have the same sign");
    EXPECT_EQ(code_of(math::find_root(cubic, 0, 2, {.tolerance = 0, .max_iterations = 1})), errc::limit_reached);
    EXPECT_EQ(code_of(math::newton(nan_of, twice, 1)), errc::not_finite);
    EXPECT_EQ(code_of(math::newton(cubic, nan_of, 1)), errc::not_finite);
    EXPECT_EQ(code_of(math::newton(square, twice, 0)), errc::zero_derivative);
    EXPECT_EQ(code_of(math::newton(cubic, [](double x) { return 3 * x * x; }, 1, {.tolerance = 0, .max_iterations = 1})), errc::limit_reached);
    EXPECT_EQ(code_of(math::minimize(square, nan, 1)), errc::not_finite);
    EXPECT_EQ(code_of(math::minimize(nan_of, 0, 1)), errc::not_finite);
    EXPECT_EQ(code_of(math::minimize(square, -1, 2, {.tolerance = 0, .max_iterations = 1})), errc::limit_reached);
    const vector<double> x0{1, 1};
    auto f_nan = [](sgcl::span<const double>) { return std::nan(""); };
    auto g_any = [](sgcl::span<const double>, sgcl::span<double> g) { g[0] = g[1] = 0; };
    EXPECT_EQ(code_of(math::nelder_mead(f_nan, x0)), errc::not_finite);
    EXPECT_EQ(code_of(math::lbfgs(f_nan, g_any, x0)), errc::not_finite);
    auto r_nan = [](sgcl::span<const double>, sgcl::span<double> r) { r[0] = std::nan(""); };
    EXPECT_EQ(code_of(math::levenberg_marquardt(r_nan, 1, x0)), errc::not_finite);
    auto r_ok = [](sgcl::span<const double> x, sgcl::span<double> r) { r[0] = x[0] - 1; };
    auto j_nan = [](sgcl::span<const double>, const sgcl::mdslice<double, 2>& j) { j(0, 0) = std::nan(""); j(0, 1) = 0; };
    EXPECT_EQ(code_of(math::levenberg_marquardt(r_ok, 1, x0, {}, j_nan)), errc::not_finite);
    EXPECT_EQ(sentence_of(math::levenberg_marquardt(r_ok, 1, x0, {}, j_nan)), "levenberg_marquardt: the Jacobian gave NaN");
}

// ---- D4: math::complex is std::complex, in fft's and eigen's signatures

static_assert(std::is_same_v<math::complex<double>, std::complex<double>>);
static_assert(std::is_same_v<math::complex<float>, std::complex<float>>);
static_assert(std::is_same_v<decltype(math::eigen(matrix()).values()), const sgcl::vector<math::complex<double>>&>);
static_assert(std::is_same_v<decltype(math::eigen(matrix()).vectors()), sgcl::mdslice<const math::complex<double>, 2>>);
static_assert(requires(const math::fft& f, sgcl::span<math::complex<float>> z) { f.forward(z); f.inverse(z); });

// ---- D5: the operators, found by argument-dependent lookup for matrices and views alike

namespace {
    using view = sgcl::mdslice<const double, 2>;
    using mutable_view = sgcl::mdslice<double, 2>;
}
// a matrix and a view, each with each: the results of the free operators of before
static_assert(std::is_same_v<decltype(std::declval<matrix>() * std::declval<matrix>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() * std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() * std::declval<matrix>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<matrix>() * std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<mutable_view>() * std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() * std::declval<mutable_view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<mutable_view>() * std::declval<mutable_view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() * 2.0), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() * 2), matrix>);
static_assert(std::is_same_v<decltype(2 * std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<matrix>() * 2), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() / 2.0), matrix>);
static_assert(std::is_same_v<decltype(std::declval<matrix>() / 2), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() * std::declval<const vector<double>&>()), vector<double>>);
static_assert(std::is_same_v<decltype(std::declval<matrix>() * std::declval<const vector<double>&>()), vector<double>>);
static_assert(std::is_same_v<decltype(std::declval<view>() + std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<matrix>() + std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(std::declval<view>() - std::declval<matrix>()), matrix>);
static_assert(std::is_same_v<decltype(-std::declval<view>()), matrix>);
static_assert(std::is_same_v<decltype(-std::declval<matrix>()), matrix>);
static_assert(!noexcept(std::declval<view>() * std::declval<view>()));
static_assert(!noexcept(std::declval<matrix>() * std::declval<matrix>()));
// what had no operator has none: a view of another rank or element type, a view and a string
namespace {
    template<class A, class B>
    concept Multiplies = requires(const A& a, const B& b) { a * b; };

    template<class A>
    concept Adds = requires(const A& a) { a + a; };

    template<class A>
    concept Negates = requires(const A& a) { -a; };
}
static_assert(Multiplies<view, view> && Adds<view> && Negates<view>);
static_assert(!Multiplies<sgcl::mdslice<const double, 1>, sgcl::mdslice<const double, 1>>);
static_assert(!Multiplies<sgcl::mdslice<const float, 2>, sgcl::mdslice<const float, 2>>);
static_assert(!Adds<sgcl::mdslice<const float, 2>> && !Negates<sgcl::mdslice<const float, 2>>);
static_assert(!Multiplies<view, string>);

TEST(MathModuleReview_Tests, TheOperatorsOfViewsAnswerAsTheMatrixs) {
    const matrix a{{1, 2}, {3, 4}};
    const matrix b{{0, 1}, {1, 0}};
    EXPECT_EQ(a.view() * b.view(), a * b);
    EXPECT_EQ(a.view().transposed() * a, a.transposed() * a);
    EXPECT_EQ(a.view() * 2, a * 2.0);
    EXPECT_EQ(2 * a.view(), 2.0 * a);
    EXPECT_EQ(a.view() / 2, a / 2.0);
    EXPECT_EQ(a.view() + b.view(), a + b);
    EXPECT_EQ(a.view() - b, a - b);
    EXPECT_EQ(-a.view(), -a);
    const vector<double> x{1, 1};
    EXPECT_EQ(a.view() * x, a * x);
    matrix m = a;
    EXPECT_EQ(m.view() * m.view(), a * a);   // two views one can write
    EXPECT_THROW((void)(a.view() * matrix{{1, 2, 3}}), std::invalid_argument);
}

// ---- D6: money::allocate reads a span, or a list in braces

static_assert(requires(const math::money& m, const vector<math::decimal>& r) { m.allocate(r); });
static_assert(requires(const math::money& m, const std::array<math::decimal, 2>& r) { m.allocate(r); });
static_assert(requires(const math::money& m, const sgcl::slice<const math::decimal>& r) { m.allocate(r); });
static_assert(requires(const math::money& m, sgcl::span<const math::decimal> r) { m.allocate(r); });
static_assert(requires(const math::money& m) { m.allocate({math::decimal(1), math::decimal(2)}); m.allocate({}); });

TEST(MathModuleReview_Tests, AllocateReadsASpanOrAListInBraces) {
    const math::money m("1.00 PLN");
    std::array<math::decimal, 3> r = {math::decimal(1), math::decimal(1), math::decimal(1)};
    auto parts = m.allocate(r);
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[0] + parts[1] + parts[2], m);
    auto same = m.allocate({math::decimal(1), math::decimal(1), math::decimal(1)});
    ASSERT_EQ(same.size(), 3u);
    EXPECT_EQ(same[0], parts[0]);
    EXPECT_THROW((void)m.allocate({}), std::invalid_argument);
    EXPECT_THROW((void)m.allocate(sgcl::span<const math::decimal>()), std::invalid_argument);
    auto one = m.allocate({math::decimal(5)});
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0], m);
}

// ---- the review's doubtful note: histogram::merge(h, h)

TEST(MathModuleReview_Tests, AHistogramMergedWithItselfDoublesIt) {
    // merge adds the other's compensated sum and then its carry: merged with
    // itself, the first add changes the carry it then reads. Doubling is
    // exact in binary, so (s - 2s) + s, the carry's change, is 0: the sum is
    // the same as a merge with a copy (no defect)
    std::mt19937_64 rng(11);
    std::uniform_real_distribution<double> d(-1e6, 1e6);
    for (int round = 0; round < 50; ++round) {
        auto h = math::histogram::linear(-1e6, 2e5, 10);
        for (int i = 0; i < 1000; ++i) {
            h.add(d(rng) * (i % 7 == 0 ? 1e10 : 1));
        }
        auto with_copy = h;   // a value: the copies are equal and apart
        const auto copy = h;
        with_copy.merge(copy);
        h.merge(h);
        EXPECT_EQ(h.count(), with_copy.count());
        EXPECT_EQ(h.sum(), with_copy.sum()) << round;
        for (size_t b = 0; b < h.bucket_count(); ++b) {
            EXPECT_EQ(h.count(b), with_copy.count(b));
        }
    }
}

// The other cause keeps its code: finite values whose SVD is not ok are
// errc::no_convergence on the same paths. No finite matrix was found that
// reaches the iteration's cap (30·k sweeps); entries near the largest double
// make the reduction to a bidiagonal overflow, which the SVD answers as not
// ok, and these finite matrices stand for that cause here
TEST(MathModuleReview_Tests, AFiniteMatrixWhoseSvdIsNotOkIsNoConvergence) {
    const double big = std::numeric_limits<double>::max();
    struct Case {
        matrix a;
        vector<double> b;
    };
    const Case cases[] = {
        {matrix{{1e308, 1e308}, {1e308, 1e308}}, vector<double>{1, 1}},
        {matrix{{big, big}, {big, -big}}, vector<double>{1, 1}},
        {matrix{{big, big, big}, {big, big, big}}, vector<double>{1, 1}},   // wide: SVD alone
    };
    for (const auto& [a, b] : cases) {
        SCOPED_TRACE(std::to_string(a.rows()) + "x" + std::to_string(a.columns()));
        const math::svd sv(a);
        ASSERT_FALSE(sv.ok());
        EXPECT_EQ(code_of(sv.solve(b)), errc::no_convergence);
        EXPECT_EQ(sentence_of(sv.solve(b)), "svd::solve: the SVD did not converge");
        EXPECT_EQ(code_of(sv.pinv()), errc::no_convergence);
        EXPECT_EQ(sentence_of(sv.pinv()), "svd::pinv: the SVD did not converge");
        EXPECT_EQ(code_of(math::rank(a)), errc::no_convergence);
        EXPECT_EQ(sentence_of(math::rank(a)), "rank: the SVD did not converge");
    }
    // least_squares reaches the SVD on a wide matrix
    EXPECT_EQ(code_of(math::least_squares(cases[2].a, cases[2].b)), errc::no_convergence);
}
