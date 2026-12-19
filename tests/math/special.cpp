//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The special functions (special.h) and the distributions
// (distributions.h) against mpmath at 50 digits (special_vectors.h, from
// tools/special_oracle.py; every input a double, every expected value the
// exact result rounded once). Each function's error bound — in ulps of the
// expected value, or relative — is the one its header states; the largest
// error seen is printed with SGCL_SPECIAL_VERBOSE set, which is how the
// bounds were placed (the measured maximum, then the header's round figure
// above it). Then the boundaries: NaN, the ends of each domain, parameters
// the constructors refuse, probabilities outside [0, 1]; and draws whose
// mean and variance the distribution predicts.
#include <tests/types.h>
#include <sgcl/math/math.h>
#include <tests/math/special_vectors.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

namespace {
    using namespace special_vectors;
    constexpr double eps = std::numeric_limits<double>::epsilon();

    // |got - want| in units of the last place of want
    double ulps(double got, double want) {
        if (std::isnan(want)) {
            return std::isnan(got) ? 0 : 1e300;
        }
        if (std::isinf(want)) {
            return got == want ? 0 : 1e300;
        }
        const double a = std::fabs(want);
        const double ulp = a == 0 ? std::numeric_limits<double>::denorm_min() : std::nextafter(a, HUGE_VAL) - a;
        return std::fabs(got - want) / ulp;
    }

    double rel(double got, double want) {
        if (want == got) {
            return 0;
        }
        if (std::isnan(want) || std::isinf(want)) {
            return 1e300;
        }
        return std::fabs(got - want) / std::max(std::fabs(want), std::numeric_limits<double>::min());
    }

    // the largest error of a set and where it was
    struct Worst {
        const char* name;
        double value = 0;
        std::string at;

        void see(double e, const std::string& where) {
            if (!(e <= value)) {
                value = e;
                at = where;
            }
        }

        ~Worst() {
            if (std::getenv("SGCL_SPECIAL_VERBOSE")) {
                std::printf("[special] %-24s worst %.3g at %s\n", name, value, at.c_str());
            }
        }
    };

    std::string args(double a, double b = NAN, double c = NAN) {
        char t[160];
        std::snprintf(t, sizeof t, "(%.17g, %.17g, %.17g)", a, b, c);
        return t;
    }

    // the bound of a tail probability: relative 1e-14, plus the rounding of
    // its exponent (a probability of 1e-200 is e^-460: 4ε·460 more), which
    // no evaluation in doubles avoids
    double tail_bound(double want, double base = 1e-14) {
        return base + 4 * eps * std::fabs(std::log(std::max(std::fabs(want), 1e-300)));
    }

    // relative where the value is a probability above the underflow, else absolute
    double prob_err(double got, double want) {
        if (std::fabs(want) < 1e-300) {
            return std::fabs(got - want) <= 1e-300 ? 0 : rel(got, want);
        }
        return rel(got, want);
    }
}

TEST(SpecialFunctions, ErfInvAgainstMpmath) {
    Worst w{"erf_inv ulp"};
    for (const auto& t : special_vectors::erf_inv) {
        const double e = ulps(math::erf_inv(t.x), t.y);
        w.see(e, args(t.x));
        EXPECT_LE(e, 4.0) << t.x;
    }
    Worst c{"erfc_inv ulp"};
    for (const auto& t : special_vectors::erfc_inv) {
        const double e = ulps(math::erfc_inv(t.x), t.y);
        c.see(e, args(t.x));
        EXPECT_LE(e, 4.0) << t.x;
    }
}

TEST(SpecialFunctions, Log1pmxAndDigammaAgainstMpmath) {
    Worst w{"log1pmx ulp"};
    for (const auto& t : special_vectors::log1pmx) {
        const double e = ulps(math::log1pmx(t.x), t.y);
        w.see(e, args(t.x));
        EXPECT_LE(e, 2.0) << t.x;
    }
    Worst p{"digamma ulp (x > 0)"}, n{"digamma abs (x < 0)"};
    for (const auto& t : special_vectors::digamma) {
        const double got = math::digamma(t.x);
        if (t.x > 0) {
            const double e = ulps(got, t.y);
            p.see(e, args(t.x));
            EXPECT_LE(e, 8.0) << t.x;
        } else {
            const double e = std::fabs(got - t.y) / std::max(1.0, std::fabs(t.y));
            n.see(e, args(t.x));
            EXPECT_LE(e, 1e-14) << t.x;
        }
    }
}

// The bounds of the incomplete functions are relative to their conditioning:
// the value at an exact double x moves by κ·ε when x moves by its own last
// bit, κ = x f(x) / F (f the density, F the value compared), which no
// evaluation in doubles avoids (the exponent of the prefix, a·ln x, is
// rounded too); the bound is 4ε·κ on top of tail_bound. For the inverses the
// same relation backwards: x within 4ε + tail_bound / κ.
TEST(SpecialFunctions, IncompleteGammaAgainstMpmath) {
    Worst small{"gamma P/Q smaller rel"}, large{"gamma P/Q larger abs"};
    for (const auto& t : special_vectors::gamma_pq) {
        const double p = math::gamma_p(t.a, t.x), q = math::gamma_q(t.a, t.x);
        // the smaller of the two relative, the larger absolute
        const bool p_small = t.p <= t.q;
        const double want = p_small ? t.p : t.q;
        const double xf = t.x * math::gamma_dist(t.a).pdf(t.x);
        const double kappa = want > 0 ? xf / want : 0;
        const double es = (p_small ? prob_err(p, t.p) : prob_err(q, t.q)) / (1 + kappa);
        const double el = (p_small ? std::fabs(q - t.q) : std::fabs(p - t.p)) / (1 + xf);
        small.see(es, args(t.a, t.x));
        large.see(el, args(t.a, t.x));
        EXPECT_LE(es, tail_bound(want) + 4 * eps) << t.a << " " << t.x << " P " << p << " " << t.p << " Q " << q << " " << t.q << " κ " << kappa;
        EXPECT_LE(el, 1e-15) << t.a << " " << t.x;
    }
    Worst inv{"gamma inverse rel (x) / bound"}, round{"gamma inverse rel (P(x)) / (1 + κ)"};
    for (const auto& t : special_vectors::gamma_inv) {
        const double x = t.upper ? math::gamma_q_inv(t.a, t.p) : math::gamma_p_inv(t.a, t.p);
        const double back = t.upper ? math::gamma_q(t.a, x) : math::gamma_p(t.a, x);
        const double kappa = t.x * math::gamma_dist(t.a).pdf(t.x) / t.p;
        round.see(rel(back, t.p) / (1 + kappa), args(t.a, t.p, t.upper));
        const double xbound = 4 * eps + tail_bound(t.p) / kappa;
        inv.see(rel(x, t.x) / xbound, args(t.a, t.p, t.upper));
        EXPECT_LE(rel(back, t.p), tail_bound(t.p) + 8 * eps * kappa) << t.a << " " << t.p << " " << t.upper;
        EXPECT_LE(rel(x, t.x), 2 * xbound) << t.a << " " << t.p << " " << t.upper;
    }
}

TEST(SpecialFunctions, IncompleteBetaAgainstMpmath) {
    Worst small{"beta I smaller rel / (1 + κ)"}, large{"beta I larger abs / (1 + x f)"};
    for (const auto& t : special_vectors::beta_inc) {
        const double i = math::beta_inc(t.a, t.b, t.x);
        const double c = 1.0 - i;
        const bool i_small = t.i <= t.c;
        const double want = i_small ? t.i : t.c;
        const double xf = std::max(t.x, 1 - t.x) * math::beta_dist(t.a, t.b).pdf(t.x);
        const double kappa = want > 0 ? xf / want : 0;
        // the complement of a value near 1 comes from the other tail: I_(1-x)(b, a)
        const double es = i_small ? prob_err(i, t.i) : prob_err(math::beta_inc(t.b, t.a, 1.0 - t.x), t.c);
        const double el = i_small ? std::fabs(c - t.c) : std::fabs(i - t.i);
        // 1 - x is exact only for x ≥ ½: the complement's reference is at the rounded 1 - x
        if (i_small || t.x >= 0.5) {
            small.see(es / (1 + kappa), args(t.a, t.b, t.x));
            // one shape at most 0.1 and the other below 10: the smaller value may be the
            // complement of the other side's (1 - J), within 8ε absolute (the header's exception)
            const bool corner = std::min(t.a, t.b) <= 0.1 && std::max(t.a, t.b) < 10;
            EXPECT_LE(es, tail_bound(want) + 4 * eps * kappa + (corner ? 8 * eps / want : 0.0))
                << t.a << " " << t.b << " " << t.x << " I " << i << " " << t.i << " κ " << kappa;
        }
        large.see(el / (1 + xf), args(t.a, t.b, t.x));
        EXPECT_LE(el, 2e-15 + 4 * eps * xf) << t.a << " " << t.b << " " << t.x;
    }
    Worst inv{"beta inverse rel / bound"};
    for (const auto& t : special_vectors::beta_inv) {
        const double x = math::beta_inc_inv(t.a, t.b, t.p);
        const double tail = std::min(t.p, 1 - t.p);
        const double kappa = std::min(t.x, 1 - t.x) * math::beta_dist(t.a, t.b).pdf(t.x) / tail;   // the root's own side
        double xbound = 16 * eps + 2 * tail_bound(tail) / kappa;
        if (!(xbound > 0)) {
            xbound = 8 * eps;   // a root at 1 in doubles (κ of 0 · ∞)
        }
        inv.see(rel(x, t.x) / xbound, args(t.a, t.b, t.p));
        EXPECT_LE(rel(x, t.x), xbound) << t.a << " " << t.b << " " << t.p;
    }
    Worst lb{"log_beta"};
    for (const auto& t : special_vectors::log_beta) {
        const double got = math::log_beta(t.a, t.b);
        const double e = std::fabs(got - t.v) / std::max(1.0, std::fabs(t.v));
        lb.see(e, args(t.a, t.b));
        EXPECT_LE(e, 4e-15) << t.a << " " << t.b;
    }
}

// Two large shapes (ν = s + s²/l ≥ 1e5: the uniform expansion), against
// mpmath.quad of the density (tools/special_oracle.py beta_quad): the
// continued fraction stopped unconverged there (review C2: I_0.5(4.5e15,
// 4.5e15) = 0.29). x exact, so no κ term: the smaller value relative within
// 1e-13 + 4ε·|ln F|, the larger absolute within 2e-15
TEST(SpecialFunctions, BetaIncLargeShapes) {
    Worst small{"beta large shapes smaller rel / bound"};
    for (const auto& t : special_vectors::beta_large) {
        const double i = math::beta_inc(t.a, t.b, t.x);
        ASSERT_FALSE(std::isnan(i)) << t.a << " " << t.b << " " << t.x;
        const bool i_small = t.i <= t.c;
        const double want = i_small ? t.i : t.c;
        // the complement's reference is at 1 - x, exact for x ≥ ½
        if (i_small || t.x >= 0.5) {
            const double got = i_small ? i : math::beta_inc(t.b, t.a, 1.0 - t.x);
            const double e = prob_err(got, want);
            small.see(e / tail_bound(want, 1e-13), args(t.a, t.b, t.x));
            EXPECT_LE(e, tail_bound(want, 1e-13)) << t.a << " " << t.b << " " << t.x << " got " << got << " want " << want;
        }
        EXPECT_LE(std::fabs((i_small ? 1.0 - i : i) - (i_small ? t.c : t.i)), 2e-15) << t.a << " " << t.b << " " << t.x;
    }
    // the symmetric middle is ½ exactly
    EXPECT_EQ(math::beta_inc(4.5e15, 4.5e15, 0.5), 0.5);
    EXPECT_EQ(math::beta_inc(1e6, 1e6, 0.5), 0.5);
    // shapes just below the expansion's reach: the continued fraction
    // converges (≈ 280 pairs; its cap gives NaN, never a partial value),
    // within the bound's 4ε·κ (κ = x f(x)/F ≈ 225 here)
    EXPECT_NEAR(math::beta_inc(4e4, 4e4, 0.5), 0.5, 4 * eps * 225);
    EXPECT_FALSE(std::isnan(math::beta_inc(5e4, 1e15, 5e-11)));
}

TEST(SpecialFunctions, Boundaries) {
    const double nan = std::nan("");
    for (auto f : {math::erf_inv, math::erfc_inv, math::digamma, math::log1pmx}) {
        EXPECT_TRUE(std::isnan(f(nan)));
    }
    EXPECT_EQ(math::erf_inv(1), HUGE_VAL);
    EXPECT_EQ(math::erf_inv(-1), -HUGE_VAL);
    EXPECT_EQ(math::erf_inv(0), 0.0);
    EXPECT_TRUE(std::signbit(math::erf_inv(-0.0)));
    EXPECT_TRUE(std::isnan(math::erf_inv(1.0000000000000002)));
    EXPECT_EQ(math::erfc_inv(0), HUGE_VAL);
    EXPECT_EQ(math::erfc_inv(2), -HUGE_VAL);
    EXPECT_EQ(math::erfc_inv(1), 0.0);
    EXPECT_TRUE(std::isnan(math::erfc_inv(-1e-300)));
    EXPECT_TRUE(std::isnan(math::erfc_inv(2.0000000000000004)));
    EXPECT_EQ(math::log1pmx(-1), -HUGE_VAL);
    EXPECT_TRUE(std::isnan(math::log1pmx(-1.0000000000000002)));
    EXPECT_EQ(math::log1pmx(0), 0.0);
    EXPECT_TRUE(std::isnan(math::digamma(0)));
    EXPECT_TRUE(std::isnan(math::digamma(-3)));
    EXPECT_TRUE(std::isnan(math::digamma(-HUGE_VAL)));
    EXPECT_EQ(math::digamma(HUGE_VAL), HUGE_VAL);
    // the incomplete functions: the domain and the ends
    EXPECT_EQ(math::gamma_p(2, 0), 0.0);
    EXPECT_EQ(math::gamma_q(2, 0), 1.0);
    EXPECT_EQ(math::gamma_p(2, HUGE_VAL), 1.0);
    EXPECT_EQ(math::gamma_q(2, HUGE_VAL), 0.0);
    EXPECT_TRUE(std::isnan(math::gamma_p(0, 1)));
    EXPECT_TRUE(std::isnan(math::gamma_p(-1, 1)));
    EXPECT_TRUE(std::isnan(math::gamma_p(1, -1)));
    EXPECT_TRUE(std::isnan(math::gamma_q(nan, 1)));
    EXPECT_TRUE(std::isnan(math::gamma_q(1, nan)));
    EXPECT_TRUE(std::isnan(math::gamma_p(HUGE_VAL, 1)));
    EXPECT_EQ(math::gamma_p_inv(3, 0), 0.0);
    EXPECT_EQ(math::gamma_p_inv(3, 1), HUGE_VAL);
    EXPECT_EQ(math::gamma_q_inv(3, 1), 0.0);
    EXPECT_EQ(math::gamma_q_inv(3, 0), HUGE_VAL);
    EXPECT_TRUE(std::isnan(math::gamma_p_inv(3, 1.5)));
    EXPECT_TRUE(std::isnan(math::gamma_p_inv(-3, 0.5)));
    EXPECT_EQ(math::beta_inc(2, 3, 0), 0.0);
    EXPECT_EQ(math::beta_inc(2, 3, 1), 1.0);
    EXPECT_TRUE(std::isnan(math::beta_inc(2, 3, 1.5)));
    EXPECT_TRUE(std::isnan(math::beta_inc(0, 3, 0.5)));
    EXPECT_TRUE(std::isnan(math::beta_inc(2, -3, 0.5)));
    EXPECT_EQ(math::beta_inc_inv(2, 3, 0), 0.0);
    EXPECT_EQ(math::beta_inc_inv(2, 3, 1), 1.0);
    EXPECT_TRUE(std::isnan(math::beta_inc_inv(2, 3, -0.1)));
    EXPECT_TRUE(std::isnan(math::log_beta(0, 1)));
    EXPECT_EQ(math::log_beta(HUGE_VAL, 1), -HUGE_VAL);
    // the fuzz harness's findings (special_property, seeds regression-*), values by mpmath:
    // the t tail of a huge df (the continued fraction near x = 1 lost a·ε: 3e-7 relative)
    EXPECT_LE(rel(math::student_t(9744803446.248867).sf(4.3171227978901259), 7.903811329290144e-06), 1e-13);
    // P(a, x) = 0.78 of a tiny shape: the root 3.613128051302638e-197 (Newton in ln x; in x it stalled)
    EXPECT_LE(rel(math::gamma_p_inv(0.00055, 0.78), 3.613128051302638e-197), 1e-12);
    // roots below the doubles: 0
    EXPECT_EQ(math::gamma_p_inv(6.3e-6, 0.97), 0.0);
    EXPECT_EQ(math::fisher_f(0.48996148637608722, 0.049787068367863944).quantile(1e-300), 0.0);
    // closed forms by hand: P(1, x) = 1 - e^-x, I_x(1, 1) = x, I_x(a, 1) = x^a
    EXPECT_LE(rel(math::gamma_p(1, 0.5), -std::expm1(-0.5)), 2 * eps);
    EXPECT_LE(rel(math::beta_inc(1, 1, 0.3), 0.3), 2 * eps);
    EXPECT_LE(rel(math::beta_inc(2.5, 1, 0.3), std::pow(0.3, 2.5)), 4 * eps);
    EXPECT_LE(rel(math::log_beta(1, 1), 0.0) + std::fabs(math::log_beta(1, 1)), 1e-300);
}

// Roots below the least normal double, 2.2e-308 (the fuzz harness
// special_property's finding, DESIGN 1633): the inverses' bracket took its
// geometric middle as √(lo·hi), which underflows to 0 there, and its step
// test 4ε·x cannot hold below the subnormals' spacing, 4.9e-324; they gave
// 0.875 of the root of the first row, and 0 for the second. The expected
// roots are the leading terms, exact to rounding at these x (the next terms
// are x times the first), by python3's math.lgamma (CPython's own, not the
// platform's lgamma the library uses):
//   I_x(a, b) = x^a / (a B(a, b)) (1 + O(x)):  x = exp((ln p + ln a + lgamma(a) + lgamma(b) - lgamma(a + b)) / a)
//   P(a, x) = x^a / Γ(a + 1) (1 + O(x)):       x = exp((ln p + lgamma(a + 1)) / a)
// A subnormal root is within the larger of 1e-12 relative and one spacing
// of the subnormals (the spacing is the larger below 4.9e-312); where p is
// itself subnormal (a first shape of 1 or a little more), the root is within
// the larger of those and 2 · 4.9e-324 / (a p) relative, p's own spacing
// carried to the root (the function at the root is not within one spacing
// of p: 207 to 2.5e6 of them where a < 1 and the root is exact, the
// review's figures)
namespace {
    constexpr double tiny = std::numeric_limits<double>::denorm_min();

    struct BetaRootRow {
        double a, b, p, x;
    };

    const BetaRootRow beta_roots[] = {
        {0.023947456792574803, 0.25406102018239907, 3.449565133539778e-08, 7.4677633779283e-311},   // the harness's input
        {0.023947456792574803, 0.25406102018239907, 3.36e-08, 2.4894383932726e-311},
        {0.05, 0.5, 3.323e-16, 9.9854511012101e-310},
        {0.2, 3.0, 1.32e-63, 1e-315},
        {0.5, 0.5, 6.366e-161, 1e-320},
        {0.5, 10.0, 6.104e-156, 3.00034905645e-312},
        {0.9, 0.3, 1.358e-279, 4.99837091458363e-310},
        {0.023947456792574803, 0.25406102018239907, 1.84e-08, 2.96e-322},
    };

    // isf(q): the root of I_x(a, b) = 1 - q, exact in doubles
    const BetaRootRow beta_isf_roots[] = {
        {0.023947456792574803, 0.25406102018239907, 0.9999999655043487, 7.4677633779283e-311},
        {0.023947456792574803, 0.25406102018239907, 0.9999999664, 2.4894384072536e-311},
        {0.05, 0.5, 0.9999999999999997, 1.04566014242359e-309},
    };

    struct GammaRootRow {
        double a, p, x;
    };

    const GammaRootRow gamma_roots[] = {
        {0.5, 1.128e-160, 9.995e-321},
        {0.1, 9.988e-32, 6.000564058926e-311},
        {0.02, 5.068e-07, 9.95918754e-316},
        {0.9, 8.259e-279, 9.99991839156434e-310},
        {0.3, 2.119e-97, 4e-323},
        {1.0, 1e-310, 1e-310},
    };

    // a ≥ 1, p normal, the root near or above the least normal: 1e-12 relative
    const GammaRootRow gamma_normal_roots[] = {
        {1.0005, 6.212127947880668e-308, 8.848278918108395e-308},
        {1.1, 3e-300, 5.301677245548307e-273},
    };

    // a ≥ 1, p subnormal
    const GammaRootRow gamma_subnormal_p[] = {
        {1.0005, 1e-312, 1.432233522647e-312},
        {1.0005, 4.17e-321, 6.033e-321},
        {1.0005, 1e-310, 1.4289411212608e-310},
        {1.1, 1e-320, 1.2848253976322948e-291},
    };

    bool near_subnormal_root(double got, double want) {
        return std::fabs(got - want) <= std::max(1e-12 * want, tiny);
    }

    // a subnormal p: also its spacing carried to the root, 2 · 4.9e-324 / (a p) relative
    bool near_subnormal_p_root(double got, double want, double a, double p) {
        return std::fabs(got - want) <= std::max(std::max(1e-12 * want, tiny), 2 * tiny / (a * p) * want);
    }
}

TEST(SpecialFunctions, SubnormalRootsAgainstTheLeadingTerm) {
    for (const auto& r : beta_roots) {
        ASSERT_LT(r.x, std::numeric_limits<double>::min());
        const double x = math::beta_inc_inv(r.a, r.b, r.p);
        EXPECT_TRUE(near_subnormal_root(x, r.x)) << args(r.a, r.b, r.p) << " " << x << " want " << r.x;
    }
    for (const auto& r : gamma_roots) {
        ASSERT_LT(r.x, std::numeric_limits<double>::min());
        const double x = math::gamma_p_inv(r.a, r.p);
        EXPECT_TRUE(near_subnormal_root(x, r.x)) << args(r.a, r.p) << " " << x << " want " << r.x;
    }
    // a ≥ 1 where p and the root are near the least normal double: the
    // tail's rate (ln P)' passed the doubles there and lost the step, and
    // the bracket's middle underflowed (the first row gave 0)
    for (const auto& r : gamma_normal_roots) {
        const double x = math::gamma_p_inv(r.a, r.p);
        EXPECT_LE(rel(x, r.x), 1e-12) << args(r.a, r.p) << " " << x << " want " << r.x;
    }
    // p itself subnormal: the root within the larger of 1e-12 relative, a
    // spacing and 2 · 4.9e-324 / (a p) relative
    for (const auto& r : gamma_subnormal_p) {
        const double x = math::gamma_p_inv(r.a, r.p);
        EXPECT_TRUE(near_subnormal_p_root(x, r.x, r.a, r.p)) << args(r.a, r.p) << " " << x << " want " << r.x;
    }
    const double x = math::beta_inc_inv(1.0005, 0.5, 1e-312);
    EXPECT_TRUE(near_subnormal_p_root(x, 2.863422412773e-312, 1.0005, 1e-312)) << x;
}

namespace {
    // Both shapes 1 or more, near each other, a > b, p tiny (the review's
    // D3, DESIGN 1633): Abramowitz and Stegun's start e^(2w) passed the
    // doubles, the start fell back to the mean a / (a + b), above ½, and
    // the iteration on y = 1 - x lost a root near 0 (4.44e-16 or 0). The
    // roots: I_x(a, 1) = x^a, so x = p^(1/a), and the leading term, both in
    // 60-digit decimals with ln B(a, b) from python3's math.lgamma; fisher_f
    // of (2a, 2b) is (b / a) x / (1 - x)
    const BetaRootRow close_shape_roots[] = {
        {1.0005, 1.0, 1e-200, 1.2587805534178824e-200},
        {1.0005, 1.0, 1e-310, 1.4286391220483303e-310},
        {1.1, 1.05, 1e-300, 1.7875075807901764e-273},
        {1.1, 1.05, 1e-250, 5.0908857051912861e-228},
        {1.05, 1.1, 1e-300, 1.7579979998581173e-286},   // the other order, right on the old code too
    };

    const double close_shape_f[] = {1.2581514776790429e-200, 1.4279251594685729e-310, 1.7062572362088047e-273,
                                    4.8594818095007725e-228, 1.8417121903275514e-286};
}

TEST(SpecialFunctions, CloseShapesOfOneOrMoreAgainstTheLeadingTerm) {
    for (const auto& r : close_shape_roots) {
        const double x = math::beta_inc_inv(r.a, r.b, r.p);
        if (r.x < std::numeric_limits<double>::min()) {
            EXPECT_TRUE(near_subnormal_root(x, r.x)) << args(r.a, r.b, r.p) << " " << x << " want " << r.x;
        } else {
            EXPECT_LE(rel(x, r.x), 1e-12) << args(r.a, r.b, r.p) << " " << x << " want " << r.x;
        }
    }
}

TEST(Distributions, CloseShapesOfOneOrMoreAgainstTheLeadingTerm) {
    for (size_t i = 0; i < std::size(close_shape_roots); ++i) {
        const auto& r = close_shape_roots[i];
        const double q = math::beta_dist(r.a, r.b).quantile(r.p);
        const double f = math::fisher_f(2 * r.a, 2 * r.b).quantile(r.p);
        if (r.x < std::numeric_limits<double>::min()) {
            EXPECT_TRUE(near_subnormal_root(q, r.x)) << args(r.a, r.b, r.p) << " " << q << " want " << r.x;
        } else {
            EXPECT_LE(rel(q, r.x), 1e-12) << args(r.a, r.b, r.p) << " " << q << " want " << r.x;
        }
        // (b / a) x rounds once among the subnormals: within 1e-12 of the row's 1.4e-310 still
        EXPECT_LE(rel(f, close_shape_f[i]), 1e-12) << args(r.a, r.b, r.p) << " " << f << " want " << close_shape_f[i];
    }
}

TEST(Distributions, SubnormalQuantilesAgainstTheLeadingTerm) {
    for (const auto& r : beta_roots) {
        const math::beta_dist d(r.a, r.b);
        EXPECT_TRUE(near_subnormal_root(d.quantile(r.p), r.x)) << args(r.a, r.b, r.p) << " " << d.quantile(r.p) << " want " << r.x;
    }
    for (const auto& r : beta_isf_roots) {
        const math::beta_dist d(r.a, r.b);
        EXPECT_TRUE(near_subnormal_root(d.isf(r.p), r.x)) << args(r.a, r.b, r.p) << " " << d.isf(r.p) << " want " << r.x;
    }
    // a scale of 2 doubles the standard root exactly
    for (const auto& r : gamma_roots) {
        const math::gamma_dist d(r.a, 2.0);
        EXPECT_LE(std::fabs(d.quantile(r.p) - 2 * r.x), 2 * std::max(1e-12 * r.x, tiny)) << args(r.a, r.p) << " " << d.quantile(r.p) << " want " << 2 * r.x;
    }
    // a ≥ 1 near the least normal; χ² of 2a degrees is the gamma of shape a and scale 2
    for (const auto& r : gamma_normal_roots) {
        EXPECT_LE(rel(math::gamma_dist(r.a, 2.0).quantile(r.p), 2 * r.x), 1e-12) << args(r.a, r.p);
        EXPECT_LE(rel(math::chi_squared(2 * r.a).quantile(r.p), 2 * r.x), 1e-12) << args(r.a, r.p);
    }
}

// The far tails (DESIGN 1634): where the beta or gamma variable under a
// quantile or a probability falls below the least normal double, 2.2e-308,
// while the result is still a double. The old code gave student_t(1)'s
// quantile -inf from p = 2e-155 (√(ν y / x) passed the doubles), its cdf 0
// from |x| = 1.4e154 (x² did), fisher_f's quantile digits lost or 0 and its
// sf 0 past d1 x = 1.8e308, and the gamma's quantile of a large scale and
// its cdf at a small x / θ 0. Expected values: the closed forms of ν = 1
// (Cauchy: -cot(πp), the cdf atan(1/|x|) / π) and ν = 2 ((2p - 1) /
// √(2p (1 - p))), fisher_f(2, d2) (I_x(1, b) = 1 - (1 - x)^b: of d2 =
// 1.5e308, f = -ln(1 - p) and F(f) = 1 - e^-f to 1e-300), both in doubles
// here; elsewhere the leading terms in 80-digit decimals with ln Γ by
// Stirling's series in decimals (checked against python3's math.lgamma):
//   t:     t = -√ν (p ν B(ν/2, ½))^(-1/ν);  F(t) = (ν / (ν + t²))^(ν/2) / (ν B(ν/2, ½))
//   F:     x = (p a B(a, b))^(1/a), f = (d2 / d1) x / (1 - x);  sf = y^b / (b B(b, a)), y = d2 / (d1 f + d2)
//   gamma: θ (p Γ(1 + a))^(1/a);  P(a, x / θ) = (x / θ)^a / Γ(1 + a)
// each exact to rounding where the variable is below 1e-300 (the next term
// is the variable times the first). A result among the subnormals is within
// one of their spacings, 4.9e-324.
namespace {
    constexpr double max_double = std::numeric_limits<double>::max();

    // within 1e-12 relative, or one spacing of the subnormals
    bool near_far(double got, double want) {
        if (got == want) {
            return true;
        }
        return std::fabs(got - want) <= std::max(1e-12 * std::fabs(want), tiny);
    }

    // the Cauchy quantile, -cot(πp), p ≤ ½: tan(π(½ - p)) where ½ - p is
    // exact, 1 / (πp) below 1e-8 (the next term (πp)² / 3 below 4e-16)
    double cauchy_lower(double p) {
        constexpr double pi = 3.141592653589793, inv_pi = 0.3183098861837907;
        if (p >= 0.25) {
            return -std::tan(pi * (0.5 - p));
        }
        if (p >= 1e-8) {
            return -1 / std::tan(pi * p);
        }
        return -inv_pi / p;
    }

    // F(x) of the Cauchy for x < 0: atan(1/|x|) / π, 1 / (π|x|) past 1e8
    double cauchy_cdf_lower(double x) {
        constexpr double inv_pi = 0.3183098861837907;
        const double ax = std::fabs(x);
        return ax >= 1e8 ? inv_pi / ax : std::atan(1 / ax) * inv_pi;
    }

    // a probability back from the quantile: within 1e-12 of p, or two spacings of a subnormal p
    bool back_near(double back, double p) {
        return std::fabs(back - p) <= std::max(1e-12 * p, 2 * tiny);
    }

    struct FarRow {
        double a, b, p, want;
    };

    // student_t(ν).quantile(p): ν, unused, p, t
    const FarRow t_far[] = {
        {0.01, 0, 1e-3, -3.960440137152422e+268},
        {0.01, 0, 2e-3, -3.1242363916676926e+238},
        {0.1, 0, 1e-20, -1.6044257056665295e+196},
        {0.1, 0, 1e-30, -1.6044257056665068e+296},
        {0.1, 0, 1e-33, -HUGE_VAL},   // past the doubles
        {0.5, 0, 1e-100, -1.02849115631634e+199},
        {0.5, 0, 1e-150, -1.02849115631634e+299},
        {0.5, 0, 1e-160, -HUGE_VAL},
        {1.5, 0, 1e-300, -5.219469427344636e+199},
        {1.5, 0, 1e-320, -1.1245089457671423e+213},
        {2.05, 0, 1e-320, -9.072469194560233e+155},   // the root 2.5e-312: y / x passed the doubles
        {2.05, 0, 5e-324, -3.7197274186015063e+157},
        {3.0, 0, 1e-300, -1.033110836044653e+100},    // the root 2.8e-200: the code as before
    };

    // student_t(ν).cdf(t): ν, unused, t, F
    const FarRow t_cdf_far[] = {
        {0.5, 0, -1e154, 3.207009754142229e-78},   // x² a double: the code as before
        {0.5, 0, -1e200, 3.207009754142229e-101},
        {0.5, 0, -1e300, 3.207009754142229e-151},
        {1.5, 0, -1e200, 3.770852432016246e-301},
        {1.5, 0, -1e300, 0.0},                      // below the doubles
    };

    // fisher_f(1, 1e10).quantile(p): p, f
    const double f_lower_far[][2] = {
        {1e-150, 1.5707963268734365e-300}, {1e-152, 1.5707963268734366e-304}, {1e-153, 1.5707963268734366e-306},
        {1e-155, 1.57079632687343e-310},   {1e-158, 1.57079635e-316},          {1e-160, 1.5706e-320},
        {1e-161, 1.6e-322},
    };

    // gamma_dist(a, θ).quantile(p): a, θ, p, the quantile
    const FarRow gamma_far[] = {
        {0.5, 1e300, 1e-200, 7.853981633974483e-101},
        {0.5, 1e300, 1e-250, 7.853981633974484e-201},
        {0.001, 1e300, 0.3, 7.428996616023631e-224},
        {0.01, 1e200, 1e-5, 5.660738147062063e-301},
        {2.0, 1e300, 1e-320, 1.4142056902605668e+140},   // the root 1.4e-160: the code as before
    };

    // gamma_dist(a, θ).cdf(x): a, θ, x, P
    const FarRow gamma_cdf_far[] = {
        {0.01, 1e300, 1e-20, 0.0006345579205489966},
        {0.01, 1e300, 1e-30, 0.0005040472728599954},
        {0.5, 2.0, 5e-324, 1.7735048886036274e-162},   // χ² of 1: x / 2 rounded to 0
        {0.5, 2.0, 1.5e-323, 3.0718005745332645e-162},  // x / 2 = 1.5 spacings, rounded to 2
        {0.5, 1e10, 1e-310, 1.1283791670955108e-160},
    };
}

TEST(Distributions, StudentTFarTailQuantiles) {
    // ν = 1 from p = ½ to the least p whose quantile is a double, 1 / (π · 1.8e308) = 1.77e-309
    const double cauchy_p[] = {0.5, 0.4, 0.25, 0.1, 1e-2, 1e-5, 1e-8, 1e-20, 1e-100, 1e-150, 4.7e-155, 2e-155, 1e-155,
                               1e-200, 1e-300, 1e-305, 1e-307, 2e-308, 5e-309, 1.8e-309};
    const math::student_t cauchy(1);
    for (double p : cauchy_p) {
        const double want = cauchy_lower(p);
        EXPECT_LE(rel(cauchy.quantile(p), want), 1e-12) << args(p) << " " << cauchy.quantile(p) << " want " << want;
        EXPECT_LE(rel(cauchy.isf(p), -want), 1e-12) << args(p) << " " << cauchy.isf(p) << " want " << -want;
    }
    // beyond the doubles: -inf, and +inf for the isf
    for (double p : {1.7e-309, 1e-320, tiny}) {
        EXPECT_EQ(cauchy.quantile(p), -HUGE_VAL) << args(p);
        EXPECT_EQ(cauchy.isf(p), HUGE_VAL) << args(p);
    }
    // ν = 2: (2p - 1) / √(2p (1 - p)), every positive double finite
    const math::student_t two(2);
    for (double p : {0.5, 0.3, 1e-3, 1e-100, 1e-300, 1e-308, 5e-309, 2e-309, 1e-315, 1e-320, tiny}) {
        const double want = (2 * p - 1) / std::sqrt(2 * p * (1 - p));
        EXPECT_LE(rel(two.quantile(p), want), 1e-12) << args(p) << " " << two.quantile(p) << " want " << want;
        EXPECT_LE(rel(two.isf(p), -want), 1e-12) << args(p) << " " << two.isf(p) << " want " << -want;
    }
    for (const auto& r : t_far) {
        const math::student_t d(r.a);
        EXPECT_LE(rel(d.quantile(r.p), r.want), 1e-12) << args(r.a, r.p) << " " << d.quantile(r.p) << " want " << r.want;
        EXPECT_LE(rel(d.isf(r.p), -r.want), 1e-12) << args(r.a, r.p) << " " << d.isf(r.p) << " want " << -r.want;
    }
    // the round trip across the far tail
    for (double df : {1.0, 0.5, 1.5}) {
        const math::student_t d(df);
        for (double p : {1e-100, 1e-150, 1e-155, 1e-200, 1e-250, 1e-300, 1e-305, 1e-308, 1e-310, 1e-315, 1e-320}) {
            const double t = d.quantile(p);
            if (std::isfinite(t)) {
                EXPECT_TRUE(back_near(d.cdf(t), p)) << args(df, p) << " t " << t << " cdf " << d.cdf(t);
                EXPECT_TRUE(back_near(d.sf(-t), p)) << args(df, p) << " t " << t << " sf " << d.sf(-t);
            } else {
                // -inf only where the quantile is below -1.8e308: F(-1.8e308) not below p
                EXPECT_GE(d.cdf(-max_double) * (1 + 1e-12) + tiny, p) << args(df, p) << " " << d.cdf(-max_double);
            }
        }
    }
}

TEST(Distributions, StudentTFarTailProbabilities) {
    const math::student_t cauchy(1);
    for (double x : {-0.5, -1.0, -10.0, -1e5, -1e10, -1e100, -1e150, -1.3e154, -1.4e154, -1e200, -1e300, -1.7e308, -max_double}) {
        const double want = cauchy_cdf_lower(x);
        const double bound = tail_bound(want, 1e-13) + 4 * eps;   // κ = |x| f / F is 1 out there
        EXPECT_LE(prob_err(cauchy.cdf(x), want), bound) << args(x) << " " << cauchy.cdf(x) << " want " << want;
        EXPECT_LE(prob_err(cauchy.sf(-x), want), bound) << args(x) << " " << cauchy.sf(-x) << " want " << want;
    }
    // the figures of the finding: 2.27e-155 and 3.18e-301
    EXPECT_LE(rel(cauchy.cdf(-1.4e154), 2.2736420441699336e-155), 1e-13);
    EXPECT_LE(rel(cauchy.cdf(-1e300), 3.183098861837907e-301), 1e-13);
    EXPECT_TRUE(near_far(cauchy.cdf(-max_double), 1.770657516629887e-309)) << cauchy.cdf(-max_double);
    EXPECT_EQ(cauchy.sf(-1e300), 1.0);
    for (const auto& r : t_cdf_far) {
        const math::student_t d(r.a);
        EXPECT_LE(prob_err(d.cdf(r.p), r.want), tail_bound(r.want, 1e-13) + 4 * eps * r.a) << args(r.a, r.p) << " " << d.cdf(r.p);
        EXPECT_LE(prob_err(d.sf(-r.p), r.want), tail_bound(r.want, 1e-13) + 4 * eps * r.a) << args(r.a, r.p) << " " << d.sf(-r.p);
    }
    // a df small enough that the far tail's F is near ½: its complement kept
    const math::student_t small(1e-5);
    EXPECT_LE(std::fabs(small.cdf(-1e300) + small.sf(-1e300) - 1), 2 * eps);
    EXPECT_GT(small.cdf(-1e300), 0.49);
}

TEST(Distributions, FisherFFarTails) {
    const math::fisher_f lower(1, 1e10), upper(1e10, 1);
    for (const auto& r : f_lower_far) {
        const double p = r[0], want = r[1];
        EXPECT_TRUE(near_far(lower.quantile(p), want)) << args(p) << " " << lower.quantile(p) << " want " << want;
        // F(1e10, 1)'s upper tail is 1 / F(1, 1e10)'s lower one
        const double up = 1 / want;
        EXPECT_LE(rel(upper.isf(p), up), 1e-12) << args(p) << " " << upper.isf(p) << " want " << up;
        const double f = lower.quantile(p);
        if (f >= std::numeric_limits<double>::min()) {
            EXPECT_TRUE(back_near(lower.cdf(f), p)) << args(p) << " " << lower.cdf(f);
            EXPECT_TRUE(back_near(upper.sf(upper.isf(p)), p)) << args(p) << " " << upper.sf(upper.isf(p));
        }
    }
    // d2 = 1.5e308: the root d1 f / d2 below the least normal where f is
    // below 1.6 (S of z = b x up to 1.6 taken in), f = -ln(1 - p)
    const math::fisher_f wide(2, 1.5e308);
    for (double p : {1e-300, 1e-20, 1e-5, 0.1, 0.5, 0.8}) {
        const double want = -std::log1p(-p);
        EXPECT_LE(rel(wide.quantile(p), want), 1e-12) << args(p) << " " << wide.quantile(p) << " want " << want;
        EXPECT_LE(rel(wide.isf(1 - p), -std::log(1 - p)), 1e-12) << args(p) << " " << wide.isf(1 - p);
    }
    for (double f : {1e-300, 1e-20, 1e-5, 0.1, 0.69, 1.6}) {
        EXPECT_LE(rel(wide.cdf(f), -std::expm1(-f)), 1e-12) << args(f) << " " << wide.cdf(f);
        EXPECT_LE(rel(wide.sf(f), std::exp(-f)), 1e-12) << args(f) << " " << wide.sf(f);
        EXPECT_TRUE(back_near(wide.cdf(wide.quantile(-std::expm1(-f))), -std::expm1(-f))) << args(f);
    }
    // d1 x past the doubles: sf = y^(1/2) / (½ B(½, 2)), y = 1 / (4x + 1)
    const math::fisher_f four_one(4, 1);
    EXPECT_LE(rel(four_one.sf(1e308), 7.5e-155), 1e-13) << four_one.sf(1e308);
    EXPECT_LE(rel(four_one.sf(max_double), 5.593755548400155e-155), 1e-13) << four_one.sf(max_double);
    EXPECT_LE(rel(four_one.sf(1e300), 7.5e-151), 1e-13) << four_one.sf(1e300);   // the code as before
    EXPECT_EQ(four_one.cdf(1e308), 1.0);
    EXPECT_EQ(four_one.sf(HUGE_VAL), 0.0);
    // d1 x + d2 past the doubles at a value near the middle: x' = 1.5 / 2.5
    const math::fisher_f huge(1e308, 1e308);
    EXPECT_LE(rel(huge.cdf(1.5), math::beta_inc(5e307, 5e307, 0.6)), 1e-12) << huge.cdf(1.5);
}

// The beta inverse's start where the leading term's root lies below half
// the least subnormal: ln x in (-745.2, -745.13], where e^(ln x) rounds to
// 0, the start fell to the mean A / (A + B) and the iteration gave 4.44e-16
// (DESIGN 1634). The roots, by the leading term in 80-digit decimals,
// 2.36e-324 and 2.41e-324: 0 to the nearest double
namespace {
    const double window_p[] = {6.2483646602581997e-179, 6.3245553203367586e-179};
}

TEST(SpecialFunctions, BetaRootBelowHalfTheLeastSubnormal) {
    for (double p : window_p) {
        EXPECT_TRUE(near_far(math::beta_inc_inv(0.55, 0.5, p), 0.0)) << args(p) << " " << math::beta_inc_inv(0.55, 0.5, p);
    }
}

TEST(Distributions, BetaRootBelowHalfTheLeastSubnormal) {
    for (double p : window_p) {
        EXPECT_TRUE(near_far(math::beta_dist(0.55, 0.5).quantile(p), 0.0)) << args(p);
        // fisher_f(1.1, 1) of the same shapes: (1 / 1.1) x, 2.1e-324 and 2.2e-324
        EXPECT_TRUE(near_far(math::fisher_f(1.1, 1).quantile(p), 0.0)) << args(p) << " " << math::fisher_f(1.1, 1).quantile(p);
    }
    // student_t(1.1) at p = target / 2: its root is the beta root of (0.55, ½) at 2p
    const math::student_t t(1.1);
    EXPECT_LE(rel(t.quantile(3.1622776601683793e-179), -6.756040406537616e+161), 1e-12) << t.quantile(3.1622776601683793e-179);
    EXPECT_LE(rel(t.quantile(window_p[0] / 2), -6.830890992527742e+161), 1e-12) << t.quantile(window_p[0] / 2);
    EXPECT_LE(rel(t.isf(window_p[0] / 2), 6.830890992527742e+161), 1e-12) << t.isf(window_p[0] / 2);
}

TEST(Distributions, GammaFarTails) {
    for (const auto& r : gamma_far) {
        const math::gamma_dist d(r.a, r.b);
        EXPECT_LE(rel(d.quantile(r.p), r.want), 1e-12) << args(r.a, r.b, r.p) << " " << d.quantile(r.p) << " want " << r.want;
        EXPECT_TRUE(back_near(d.cdf(d.quantile(r.p)), r.p)) << args(r.a, r.b, r.p) << " " << d.cdf(d.quantile(r.p));
    }
    // the isf of q = 0.7: P = 1 - 0.7 as the double 0.7 gives it, 0.30000000000000004
    EXPECT_LE(rel(math::gamma_dist(0.001, 1e300).isf(0.7), 7.428996616025006e-224), 1e-12);
    for (const auto& r : gamma_cdf_far) {
        const math::gamma_dist d(r.a, r.b);
        EXPECT_LE(rel(d.cdf(r.p), r.want), 1e-13) << args(r.a, r.b, r.p) << " " << d.cdf(r.p) << " want " << r.want;
        EXPECT_LE(rel(d.sf(r.p), 1 - r.want), 1e-13) << args(r.a, r.b, r.p) << " " << d.sf(r.p);
        if (r.b == 2.0) {
            EXPECT_EQ(math::chi_squared(2 * r.a).cdf(r.p), d.cdf(r.p)) << args(r.a, r.p);
        }
    }
    // a scale of 1: gamma_p itself
    EXPECT_EQ(math::gamma_dist(0.5, 1.0).cdf(1e-320), math::gamma_p(0.5, 1e-320));
}

// The band just below the least normal double (DESIGN 1634, round 1): the
// leading terms formed as m 2^e keep their digits where a logarithm near
// -708 lost hundreds of spacings, and the direct forms stay where the
// variable is from 2^-1024. Expected values: the closed forms of a shape
// of 1 (P = 1 - e^-y, its root -θ ln(1 - p): y and θ p to rounding, y²
// below 1e-615 of y), the leading terms in 90-digit decimals (an own
// ln Γ) at the doubles given, x/θ and the roots exact
namespace {
    // |got - want| in spacings of want: units in its last place, a subnormal's 4.9e-324
    double spacings(double got, double want) {
        const double w = std::fabs(want);
        return std::fabs(got - want) / (std::nextafter(w, HUGE_VAL) - w);
    }

    // a bound in units for a normal want, another in spacings for a subnormal one
    bool within(double got, double want, double normal_units, double subnormal_spacings) {
        const bool sub = std::fabs(want) < std::numeric_limits<double>::min();
        return spacings(got, want) <= (sub ? subnormal_spacings : normal_units);
    }

    // gamma_dist(a, θ).cdf(x) with x/θ below 2^-1024: a, θ, x, P
    const FarRow gamma_cdf_band[] = {
        {0.5, 3.0, 9e-309, 6.180387232371034e-155},
        {0.5, 3.0, 3e-310, 1.1283791670955108e-155},
        {0.5, 3.0, 2.999999999995e-312, 1.1283791670946467e-156},
        {0.5, 3.0, 2.99999995e-316, 1.1283791578764935e-158},
        {0.5, 3.0, 3e-320, 1.1283728860584653e-160},
        {0.5, 1e10, 3.000000000000001e-299, 6.1803872323710345e-155},
        {0.5, 1e10, 9.999999999999969e-301, 1.1283791670955108e-155},
        {0.5, 1e10, 9.999999999984653e-303, 1.1283791670946467e-156},
        {0.5, 1e10, 9.999999836597144e-307, 1.1283791578764935e-158},
        {0.5, 1e10, 9.999888671827e-311, 1.1283728860584653e-160},
        {1.0005, 1e10, 3.000000000000001e-299, 2.10265477556588e-309},
        {1.0005, 1e10, 9.999999999999969e-301, 6.996940141203e-311},
        {1.0005, 1e10, 9.999999999984653e-303, 6.9808476254e-313},
        {1.0005, 1e10, 9.999999836597144e-307, 6.9487734e-317},
        {1.0005, 1e10, 9.999888671827e-311, 6.917e-321},
        {1.02, 2.0, 6e-309, 2.00879508e-315},
        {1.02, 2.0, 2e-310, 6.255643e-317},
        {1.02, 2.0, 1.999999999997e-312, 5.7052e-319},
        {1.02, 2.0, 1.99999997e-316, 5e-323},
    };

    // gamma_dist(a, θ).quantile(p) with the root below 2^-1024: a, θ, p, the quantile
    const FarRow gamma_quantile_band[] = {
        {0.5, 3.0, 6.180387232371034e-155, 9e-309},
        {0.5, 3.0, 1.1283791670955108e-155, 3e-310},
        {0.5, 3.0, 1.1283791670946467e-156, 2.999999999995e-312},
        {0.5, 3.0, 1.1283791578764935e-158, 2.99999995e-316},
        {0.5, 3.0, 1.1283728860584653e-160, 3e-320},
        {0.5, 1e10, 6.180387232371034e-155, 3.0000000000000004e-299},
        {0.5, 1e10, 1.1283791670955108e-155, 9.999999999999969e-301},
        {0.5, 1e10, 1.1283791670946467e-156, 9.999999999984653e-303},
        {0.5, 1e10, 1.1283791578764935e-158, 9.999999836597143e-307},
        {0.5, 1e10, 1.1283728860584653e-160, 9.999888671827e-311},
        {1.0005, 1e10, 2.10265477556588e-309, 3.0000000000000004e-299},
        {1.0005, 1e10, 6.996940141203e-311, 9.999999999999669e-301},
        {1.0005, 1e10, 6.9808476254e-313, 9.999999999969596e-303},
        {1.0005, 1e10, 6.9487734e-317, 9.999999836251023e-307},
        {1.0005, 1e10, 6.917e-321, 1.0000104348087e-310},
        {1.02, 2.0, 2.00879508e-315, 6.000000004834735e-309},
        {1.02, 2.0, 6.255643e-317, 1.99999993940907e-310},
        {1.02, 2.0, 5.7052e-319, 2.00000303198e-312},
        {1.02, 2.0, 5e-323, 2.08065134e-316},
    };

    // student_t(ν).cdf(t) with ν/(ν + t²) below 2^-1024: ν, unused, t, F
    const FarRow t_cdf_band[] = {
        {0.5, 0, -1.2909944487358056e+154, 2.822526924631471e-78},
        {0.5, 0, -7.071067811865475e+154, 1.20602908009855e-78},
        {0.5, 0, -7.071067811865476e+155, 3.813798817509066e-79},
        {0.5, 0, -7.071067811865476e+159, 3.8137988175090656e-81},
        {0.5, 0, -7.071067811865476e+299, 3.813798817509066e-151},
        {1.0, 0, -1.8257418583505536e+154, 1.7434550493976418e-155},
        {1.0, 0, -1e+155, 3.1830988618379066e-156},
        {1.0, 0, -1e+160, 3.1830988618379067e-161},
        {1.0, 0, -1e+300, 3.1830988618379065e-301},
        {1.0, 0, -1.4454397707812e307, 2.202166376062542e-308},   // the review's: the top of the subnormals
        {1.5, 0, -2.2360679774997897e+154, 1.1277479176761138e-232},
        {1.5, 0, -1.224744871391589e+155, 8.797739386676041e-234},
        {1.5, 0, -1.2247448713915891e+160, 2.7820894722469105e-241},
        {1.5, 0, -1.224744871391589e+200, 2.7820894722469108e-301},
        {2.0, 0, -2.581988897471611e+154, 7.5e-310},
        {2.0, 0, -1.414213562373095e+155, 2.5e-311},
        {2.0, 0, -1.4142135623730952e+158, 2.5e-317},
        {2.0, 0, -1.414213562373095e+160, 2.5e-321},
    };

    // student_t(ν).quantile(p) with the root ν/t² below 2^-1023: ν, unused, p, t
    const FarRow t_quantile_band[] = {
        {0.5, 0, 3.813798817509066e-78, -7.071067811865475e+153},
        {0.5, 0, 2.822526924631471e-78, -1.2909944487358054e+154},
        {0.5, 0, 3.813798817507603e-79, -7.0710678118709e+155},
        {0.5, 0, 3.813788202883372e-81, -7.071107172647217e+159},
        {1.0, 0, 3.1830988618379068e-155, -1e+154},
        {1.0, 0, 3.16e-155, -1.0073097664044009e+154},   // where round 0 was 2.8e-14 off
        {1.0, 0, 1.7434550493976418e-155, -1.8257418583505536e+154},
        {1.0, 0, 3.1830988618354644e-157, -1.0000000000007673e+156},
        {1.0, 0, 3.183081143359527e-161, -1.0000055664551363e+160},
        {1.5, 0, 2.7820894722469105e-232, -1.224744871391589e+154},
        {1.5, 0, 8.797739386676021e-234, -1.224744871391591e+155},
        {1.5, 0, 2.782066242844194e-241, -1.224751688878969e+160},
        {2.0, 0, 2.5e-309, -1.4142135623730944e+154},
        {2.0, 0, 7.5e-310, -2.5819888974716108e+154},
        {2.0, 0, 2.5e-313, -1.4142135623706866e+156},
        {2.0, 0, 2.5e-321, -1.414221434529443e+160},
    };
}

TEST(Distributions, FarTailsBelowTheLeastNormal) {
    // a shape of 1: correctly rounded, as the direct forms were
    const double x = 4.365158322468941e-308;
    EXPECT_EQ(math::chi_squared(2).cdf(x), x * 0.5);
    EXPECT_EQ(math::chi_squared(2).sf(x), 1.0);
    const double p = 2.18776e-318;
    EXPECT_EQ(math::gamma_dist(1, 1e10).quantile(p), 1e10 * p);
    EXPECT_EQ(math::gamma_dist(1, 3).quantile(1e-310), 3 * 1e-310);
    EXPECT_EQ(math::chi_squared(2).quantile(1e-310), 2 * 1e-310);
    for (double th : {3.0, 1e10, 1e300}) {
        for (double y : {2e-308, 6e-309, 1e-310, 1e-320}) {
            const double xs = y * th;
            EXPECT_EQ(math::gamma_dist(1, th).cdf(xs), xs / th) << args(th, y);
        }
    }
    // other shapes: within 2 units of their last place, a subnormal P within one spacing
    for (const auto& r : gamma_cdf_band) {
        const math::gamma_dist d(r.a, r.b);
        EXPECT_TRUE(within(d.cdf(r.p), r.want, 2, 1)) << args(r.a, r.b, r.p) << " " << d.cdf(r.p) << " want " << r.want;
        EXPECT_EQ(d.sf(r.p), 1 - d.cdf(r.p)) << args(r.a, r.b, r.p);
        if (r.b == 2.0) {
            EXPECT_EQ(math::chi_squared(2 * r.a).cdf(r.p), d.cdf(r.p)) << args(r.a, r.p);
        }
    }
    // the quantile: within 3 units, a subnormal within 2 spacings
    for (const auto& r : gamma_quantile_band) {
        const math::gamma_dist d(r.a, r.b);
        EXPECT_TRUE(within(d.quantile(r.p), r.want, 3, 2)) << args(r.a, r.b, r.p) << " " << d.quantile(r.p) << " want " << r.want;
        if (r.b == 2.0) {
            EXPECT_EQ(math::chi_squared(2 * r.a).quantile(r.p), d.quantile(r.p)) << args(r.a, r.p);
        }
    }
    // student_t: within 3 units, a subnormal cdf within 2 spacings
    for (const auto& r : t_cdf_band) {
        const math::student_t d(r.a);
        EXPECT_TRUE(within(d.cdf(r.p), r.want, 3, 2)) << args(r.a, r.p) << " " << d.cdf(r.p) << " want " << r.want;
        EXPECT_EQ(d.sf(-r.p), d.cdf(r.p)) << args(r.a, r.p);
    }
    for (const auto& r : t_quantile_band) {
        const math::student_t d(r.a);
        EXPECT_TRUE(within(d.quantile(r.p), r.want, 3, 3)) << args(r.a, r.p) << " " << d.quantile(r.p) << " want " << r.want;
        EXPECT_EQ(d.isf(r.p), -d.quantile(r.p)) << args(r.a, r.p);
    }
}

namespace {
    // the distribution of a row of the vectors, by kind and parameters
    template<class F>
    void with_dist(const Dist& t, F f) {
        switch (t.kind) {
            case Kind::normal: f(math::normal(t.p1, t.p2)); break;
            case Kind::lognormal: f(math::lognormal(t.p1, t.p2)); break;
            case Kind::uniform: f(math::uniform(t.p1, t.p2)); break;
            case Kind::exponential: f(math::exponential(t.p1)); break;
            case Kind::gamma: f(math::gamma_dist(t.p1, t.p2)); break;
            case Kind::beta: f(math::beta_dist(t.p1, t.p2)); break;
            case Kind::chi2: f(math::chi_squared(t.p1)); break;
            case Kind::t: f(math::student_t(t.p1)); break;
            case Kind::f: f(math::fisher_f(t.p1, t.p2)); break;
        }
    }

    const char* kind_name(Kind k) {
        static const char* names[] = {"normal", "lognormal", "uniform", "exponential", "gamma", "beta", "chi2", "t", "f"};
        return names[int(k)];
    }
}

TEST(Distributions, AgainstMpmath) {
    // the bounds relative to the conditioning, as for the incomplete functions
    // above: the cdf and sf within tail_bound + 4ε·κ, κ = |x| f(x) / F; the
    // density within 1e-13 + 4ε·|x (ln f)'(x)| (the derivative of the
    // logarithm by a central difference of log_pdf: a tolerance only)
    Worst pdf{"dist pdf rel / bound"}, cdf{"dist cdf/sf rel / bound"};
    for (const auto& t : special_vectors::dists) {
        with_dist({t.kind, t.p1, t.p2, 0, 0, 0, 0}, [&](const auto& d) {
            const std::string where = std::string(kind_name(t.kind)) + args(t.p1, t.p2, t.x);
            const double h = 1e-6 * std::max(std::fabs(t.x), 1e-300);
            const double slope = t.x != 0 ? std::fabs(t.x * (d.log_pdf(t.x + h) - d.log_pdf(t.x - h)) / (2 * h)) : 0.0;
            const double pbound = 1e-13 + 4 * eps * (std::isfinite(slope) ? slope : 0.0);
            const double ep = prob_err(d.pdf(t.x), t.pdf);
            pdf.see(ep / pbound, where);
            EXPECT_LE(ep, pbound) << where << " pdf " << d.pdf(t.x) << " " << t.pdf;
            const double xf = std::fabs(t.x) * t.pdf;
            const double cb = tail_bound(t.cdf, 1e-13) + (t.cdf > 0 ? 4 * eps * xf / t.cdf : 0.0);
            const double sb = tail_bound(t.sf, 1e-13) + (t.sf > 0 ? 4 * eps * xf / t.sf : 0.0);
            const double ec = prob_err(d.cdf(t.x), t.cdf), es = prob_err(d.sf(t.x), t.sf);
            cdf.see(std::max(ec / cb, es / sb), where);
            EXPECT_LE(ec, cb) << where << " cdf " << d.cdf(t.x) << " " << t.cdf;
            EXPECT_LE(es, sb) << where << " sf " << d.sf(t.x) << " " << t.sf;
            if (t.pdf >= std::numeric_limits<double>::min() && t.pdf < HUGE_VAL) {   // a subnormal reference has lost digits
                EXPECT_LE(std::fabs(d.log_pdf(t.x) - std::log(t.pdf)), 2e-13 * std::max(1.0, std::fabs(std::log(t.pdf))) + 4 * eps * slope) << where;
            }
        });
    }
    Worst q{"dist quantile/isf rel"};
    for (const auto& t : special_vectors::quants) {
        with_dist({t.kind, t.p1, t.p2, 0, 0, 0, 0}, [&](const auto& d) {
            const std::string where = std::string(kind_name(t.kind)) + args(t.p1, t.p2, t.p);
            const double eq = t.quantile == 0 ? std::fabs(d.quantile(t.p)) : rel(d.quantile(t.p), t.quantile);
            const double ei = t.isf == 0 ? std::fabs(d.isf(t.p)) : rel(d.isf(t.p), t.isf);
            q.see(std::max(eq, ei), where);
            EXPECT_LE(eq, 1e-12) << where << " " << d.quantile(t.p) << " " << t.quantile;
            EXPECT_LE(ei, 1e-12) << where << " " << d.isf(t.p) << " " << t.isf;
        });
    }
    // the standard normal's own bound: 4 ulp (a location and scale add their own rounding)
    for (const auto& t : special_vectors::quants) {
        if (t.kind == Kind::normal && t.p1 == 0 && t.p2 == 1) {
            math::normal d;
            EXPECT_LE(ulps(d.quantile(t.p), t.quantile), 4.0) << t.p;
        }
    }
}

TEST(Distributions, DiscreteAgainstMpmath) {
    Worst m{"discrete pmf/cdf/sf rel / bound"};
    for (const auto& t : special_vectors::discretes) {
        double pmf, cdf, sf;
        if (t.binomial) {
            math::binomial d(t.n, t.p);
            pmf = d.pmf(t.k);
            cdf = d.cdf(t.k);
            sf = d.sf(t.k);
        } else {
            math::poisson d(t.p);
            pmf = d.pmf(t.k);
            cdf = d.cdf(t.k);
            sf = d.sf(t.k);
        }
        const std::string where = (t.binomial ? "binomial" : "poisson") + args(double(t.n), t.p, double(t.k));
        // the conditioning on the parameter: ∂P(X ≤ k)/∂p = -n b(k; n - 1, p), ∂/∂λ = -poisson's pmf(k)
        const double dp = t.binomial ? (t.n > 0 ? t.p * double(t.n) * math::binomial(t.n - 1, t.p).pmf(t.k) : 0.0) : t.p * t.pmf;
        const double cb = tail_bound(t.cdf, 1e-13) + (t.cdf > 0 ? 8 * eps * dp / t.cdf : 0.0);
        const double sb = tail_bound(t.sf, 1e-13) + (t.sf > 0 ? 8 * eps * dp / t.sf : 0.0);
        const double pb = tail_bound(t.pmf, 1e-13);
        const double e = std::max({prob_err(pmf, t.pmf) / pb, prob_err(cdf, t.cdf) / cb, prob_err(sf, t.sf) / sb});
        m.see(e, where);
        EXPECT_LE(prob_err(pmf, t.pmf), pb) << where << " pmf " << pmf << " " << t.pmf;
        EXPECT_LE(prob_err(cdf, t.cdf), cb) << where << " cdf " << cdf << " " << t.cdf;
        EXPECT_LE(prob_err(sf, t.sf), sb) << where << " sf " << sf << " " << t.sf;
    }
    for (const auto& t : special_vectors::discrete_quants) {
        if (t.binomial) {
            math::binomial d(t.n, t.p);
            EXPECT_EQ(d.quantile(t.prob), t.quantile) << t.n << " " << t.p << " " << t.prob;
            EXPECT_EQ(d.isf(t.prob), t.isf) << t.n << " " << t.p << " " << t.prob;
        } else {
            math::poisson d(t.p);
            EXPECT_EQ(d.quantile(t.prob), t.quantile) << t.p << " " << t.prob;
            EXPECT_EQ(d.isf(t.prob), t.isf) << t.p << " " << t.prob;
        }
    }
}

// n to 2^53 at the middle (review C2: binomial(2^53, ½).cdf(2^52) was
// 0.291), against mpmath.quad; p of ½ or ¼ (1 - p exact) and 0.3 (the
// library's I takes y = p): within 1e-13 + 4ε·|ln F| without the
// parameter's κ, the pmf too (k - np formed with one rounding)
TEST(Distributions, BinomialMedianToTwoToThe53) {
    for (const auto& t : special_vectors::binomial_large) {
        math::binomial d(t.n, t.p);
        const std::string where = "binomial" + args(double(t.n), t.p, double(t.k));
        EXPECT_LE(prob_err(d.cdf(t.k), t.cdf), tail_bound(t.cdf, 1e-13)) << where << " cdf " << d.cdf(t.k) << " " << t.cdf;
        EXPECT_LE(prob_err(d.sf(t.k), t.sf), tail_bound(t.sf, 1e-13)) << where << " sf " << d.sf(t.k) << " " << t.sf;
        EXPECT_LE(prob_err(d.pmf(t.k), t.pmf), tail_bound(t.pmf, 1e-13)) << where << " pmf " << d.pmf(t.k) << " " << t.pmf;
    }
    const uint64_t n = uint64_t(1) << 53;
    math::binomial d(n, 0.5);
    EXPECT_EQ(d.quantile(0.5), n / 2);
    EXPECT_EQ(d.isf(0.5), n / 2);
    EXPECT_GT(d.cdf(n / 2), 0.5);
    EXPECT_LT(d.cdf(n / 2 - 1), 0.5);
}

TEST(Distributions, Boundaries) {
    const double nan = std::nan("");
    EXPECT_THROW(math::normal(0, 0), std::invalid_argument);
    EXPECT_THROW(math::normal(0, -1), std::invalid_argument);
    EXPECT_THROW(math::normal(nan, 1), std::invalid_argument);
    EXPECT_THROW(math::normal(0, HUGE_VAL), std::invalid_argument);
    EXPECT_THROW(math::lognormal(0, 0), std::invalid_argument);
    EXPECT_THROW(math::uniform(1, 1), std::invalid_argument);
    EXPECT_THROW(math::uniform(-1e308, 1e308), std::invalid_argument);   // the width past the doubles
    EXPECT_THROW(math::exponential(0), std::invalid_argument);
    EXPECT_THROW(math::gamma_dist(0), std::invalid_argument);
    EXPECT_THROW(math::gamma_dist(1, 0), std::invalid_argument);
    EXPECT_THROW(math::beta_dist(1, 0), std::invalid_argument);
    EXPECT_THROW(math::chi_squared(0), std::invalid_argument);
    EXPECT_THROW(math::student_t{nan}, std::invalid_argument);
    EXPECT_THROW(math::fisher_f(1, 0), std::invalid_argument);
    EXPECT_THROW(math::binomial((uint64_t(1) << 53) + 1, 0.5), std::invalid_argument);
    EXPECT_THROW(math::binomial(10, 1.5), std::invalid_argument);
    EXPECT_THROW(math::poisson(0), std::invalid_argument);
    EXPECT_THROW(math::poisson(0x1p63), std::invalid_argument);
    math::normal n;
    EXPECT_EQ(n.mean(), 0.0);
    EXPECT_EQ(n.sd(), 1.0);
    EXPECT_EQ(n.variance(), 1.0);
    EXPECT_TRUE(std::isnan(n.cdf(nan)));
    EXPECT_TRUE(std::isnan(n.quantile(1.5)));
    EXPECT_TRUE(std::isnan(n.quantile(nan)));
    EXPECT_EQ(n.quantile(0), -HUGE_VAL);
    EXPECT_EQ(n.quantile(1), HUGE_VAL);
    EXPECT_EQ(n.isf(0), HUGE_VAL);
    EXPECT_EQ(n.cdf(-HUGE_VAL), 0.0);
    EXPECT_EQ(n.sf(HUGE_VAL), 0.0);
    // a tail far out keeps its digits: sf(30) = ½ erfc(30/√2) = 4.906713927148187e-198 (mpmath)
    EXPECT_LE(rel(n.sf(30), 4.906713927148187e-198), 4 * eps);
    EXPECT_LE(rel(n.cdf(-30), 4.906713927148187e-198), 4 * eps);
    // degenerate small deviation: still a density
    math::normal narrow(1, 1e-300);
    EXPECT_EQ(narrow.cdf(1), 0.5);
    EXPECT_EQ(narrow.cdf(0.999), 0.0);
    // the ends of the supports
    EXPECT_EQ(math::exponential(2).pdf(-1), 0.0);
    EXPECT_EQ(math::exponential(2).cdf(-1), 0.0);
    EXPECT_EQ(math::gamma_dist(0.5).pdf(0), HUGE_VAL);
    EXPECT_EQ(math::gamma_dist(1, 2).pdf(0), 0.5);
    EXPECT_EQ(math::gamma_dist(2).pdf(0), 0.0);
    EXPECT_EQ(math::beta_dist(1, 3).pdf(0), 3.0);
    EXPECT_EQ(math::beta_dist(0.5, 3).pdf(0), HUGE_VAL);
    EXPECT_EQ(math::beta_dist(2, 3).pdf(1.5), 0.0);
    EXPECT_EQ(math::lognormal().pdf(0), 0.0);
    EXPECT_EQ(math::lognormal().cdf(-1), 0.0);
    EXPECT_EQ(math::fisher_f(2, 3).pdf(0), 1.0);
    EXPECT_EQ(math::uniform(0, 2).quantile(1), 2.0);
    EXPECT_EQ(math::uniform(0, 2).isf(1), 0.0);
    EXPECT_EQ(math::student_t(3).cdf(0), 0.5);
    EXPECT_EQ(math::student_t(3).quantile(0.5), 0.0);
    EXPECT_TRUE(std::isnan(math::student_t(1).mean()));
    EXPECT_EQ(math::student_t(1.5).variance(), HUGE_VAL);
    EXPECT_TRUE(std::isnan(math::fisher_f(3, 2).mean()));
    // discrete ends
    math::binomial b(10, 0.3);
    EXPECT_EQ(b.pmf(11), 0.0);
    EXPECT_EQ(b.cdf(10), 1.0);
    EXPECT_EQ(b.sf(10), 0.0);
    EXPECT_EQ(b.quantile(0), 0u);
    EXPECT_EQ(b.quantile(1), 10u);
    EXPECT_EQ(b.quantile(1.5), UINT64_MAX);
    EXPECT_EQ(b.isf(nan), UINT64_MAX);
    EXPECT_EQ(math::binomial(0, 0.3).pmf(0), 1.0);
    EXPECT_EQ(math::binomial(5, 0).pmf(0), 1.0);
    EXPECT_EQ(math::binomial(5, 1).pmf(5), 1.0);
    EXPECT_EQ(math::binomial(5, 1).cdf(4), 0.0);
    math::poisson p(3);
    EXPECT_EQ(p.quantile(1), UINT64_MAX);
    EXPECT_EQ(p.isf(0), UINT64_MAX);
    EXPECT_EQ(p.isf(1), 0u);
    EXPECT_LE(rel(p.pmf(0), std::exp(-3.0)), 2 * eps);
}

TEST(Distributions, DrawsHaveThePredictedMoments) {
    // n = 200 000 draws from a fixed seed: the sample mean within 6 standard
    // errors of the mean, the variance within 6 of its own (the fourth
    // moment taken from the draws), and a two-sided KS test of the draws
    // against the cdf not below 1e-6
    math::random r(627);
    const size_t n = 200000;
    auto check = [&](const char* name, auto&& d) {
        std::vector<double> x(n);
        for (auto& v : x) {
            v = double(d.sample(r));
        }
        math::summary s(x);
        const double m = d.mean(), v = d.variance();
        EXPECT_LE(std::fabs(s.mean() - m), 6 * std::sqrt(v / double(n))) << name;
        double m4 = 0;
        for (double e : x) {
            m4 += std::pow(e - m, 4);
        }
        m4 /= double(n);
        EXPECT_LE(std::fabs(s.variance() - v), 6 * std::sqrt(std::max(m4 - v * v, 0.0) / double(n))) << name;
        return x;
    };
    check("normal", math::normal(3, 2));
    check("lognormal", math::lognormal(0, 0.5));
    check("uniform", math::uniform(-1, 3));
    check("exponential", math::exponential(4));
    check("gamma 0.3", math::gamma_dist(0.3, 2));
    check("gamma 7", math::gamma_dist(7, 0.5));
    check("beta", math::beta_dist(2, 5));
    check("chi2", math::chi_squared(5));
    check("t", math::student_t(9));
    check("f", math::fisher_f(5, 12));
    check("binomial", math::binomial(40, 0.3));
    check("poisson", math::poisson(7.5));
    math::gamma_dist g(2.5, 1.5);
    auto x = check("gamma 2.5", g);
    auto ks = math::ks_test(x, [&](double v) { return g.cdf(v); });
    EXPECT_GT(ks.p_value, 1e-6) << ks.statistic;
}
