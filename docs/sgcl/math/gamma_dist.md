[sgcl](../README.md) › [math](README.md)

# sgcl::math::gamma_dist

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class gamma_dist {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::gamma_dist` is the gamma distribution of a shape k and a scale θ: the wait for the k-th event of a
Poisson process of rate 1/θ, and a family of positive variables with a skew. scipy's `stats.gamma(k, scale=θ)`,
gonum's `distuv.Gamma` (with a rate). Named `gamma_dist` because `std::tgamma` and the special function
[gamma_p](gamma_p.md) have the name.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters. Where the standard root x/θ falls among the subnormal
  doubles (below 2.2e-308) or below them, a scale θ of 1 or less, or a root of 2^-1024 = 5.6e-309 or more, gives θ
  times that root, which is within the larger of 1e-12 relative and one of their spacings, 4.9e-324 (the larger below
  4.9e-312), and where p is itself subnormal within the larger of those and 2 · 4.9e-324 / (k p) relative, p's own
  spacing carried to the root; a scale above 1 and a root below 2^-1024 give the quantile from the tail's leading term
  instead, θ (p Γ(1 + k))^(1/k), exact to rounding there and formed as m·2^e, so only its last step rounds: measured
  within 3 units in the last place for k from 0.3 (below, its condition 1/k multiplies that), a subnormal quantile
  within 2 spacings, k = 1 correctly rounded
  (`gamma_dist(0.5, 1e300).quantile(1e-200)` is 7.85e-101). `cdf` and `sf` at an x with x/θ below 2^-1024 (a scale
  and a shape other than 1) take P = (x/θ)^k / Γ(1 + k) formed the same way: measured within 2 units, a subnormal P
  within one spacing; elsewhere [gamma_p](gamma_p.md) at x/θ, within the bound above (k = 1: x/θ correctly rounded).

## How it works

`cdf` and `sf` are [gamma_p](gamma_p.md) and [gamma_q](gamma_q.md) at x/θ, `quantile` and `isf` their inverses
[gamma_p_inv](gamma_p_inv.md) and [gamma_q_inv](gamma_q_inv.md) times θ; where x/θ falls below 2^-1024 (θ and k not
1), or the root does and θ is above 1, the leading term of the Accuracy rule stands in, formed as m·2^e (a logarithm
near −708 would carry |ln| ε, hundreds of spacings of a result there). The density's
x^(k−1) e^(−x/θ) / Γ(k) is formed with Stirling's correction for a large k, so it keeps its digits. `sample` is
Marsaglia and Tsang's method (a normal and a uniform draw of the [random](random/README.md) given, accepted nearly
always), a shape below 1 by Γ(k + 1)·U^(1/k).

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit gamma_dist(double shape, double scale = 1)`: k and θ above 0 and finite |
| `shape`, `scale` | `double shape() const noexcept`, `double scale() const noexcept`: k and θ |
| `mean` | `double mean() const noexcept`: kθ |
| `variance` | `double variance() const noexcept`: kθ² |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: x^(k−1) e^(−x/θ) / (Γ(k) θ^k) for x ≥ 0; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: P(k, x/θ) |
| `sf` | `double sf(double x) const noexcept`: Q(k, x/θ), on its own |
| `quantile` | `double quantile(double p) const noexcept`: θ·P⁻¹(k, p) |
| `isf` | `double isf(double q) const noexcept`: θ·Q⁻¹(k, q) |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Constant: the incomplete gamma functions and their inverses are bounded ([gamma_p](gamma_p.md)); `sample` takes a few
draws on average.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::gamma_dist g(3, 2);
    println("{} {}", g.mean(), g.variance());
    println("{:.6f} {:.6f}", g.cdf(6), g.quantile(0.5));
    println("{:.6e}", g.sf(100));
}
```

Output:

```text
6 12
0.576810 5.348121
2.509304e-19
```

## See also

- [gamma_p](gamma_p.md), [gamma_q](gamma_q.md)
- [chi_squared](chi_squared.md): the gamma of shape df/2 and scale 2
- [exponential](exponential.md): the gamma of shape 1
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
