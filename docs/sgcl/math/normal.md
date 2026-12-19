[sgcl](../README.md) › [math](README.md)

# sgcl::math::normal

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class normal {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::normal` is the normal (Gaussian) distribution of a mean μ and a standard deviation σ: its density, its
distribution function and the complement, their inverses, its moments and a draw. scipy's `stats.norm`, gonum's
`distuv.Normal`; `std::normal_distribution` only draws. The default is the standard normal, μ = 0 and σ = 1.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters. The standard normal's quantile is within 4 ulp, and its
  `cdf` and `sf` keep a few ulp down to 1e-300 (`sf(30)` is 4.9e-198, not 0); a location and a scale add the rounding
  of μ + σ·z.

## How it works

`cdf` and `sf` are erfc of the standardized argument with the rounding of (x − μ)/σ corrected, so the tails are
relative to a few ulp. `quantile` and `isf` scale and shift the standard normal's quantile: three rational functions,
no iteration, a few nanoseconds. `sample` is μ + σ times the `next_normal()` of the [random](random/README.md) given.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit normal(double mean = 0, double sd = 1)`: μ finite, σ above 0 and finite |
| `mean`, `sd` | `double mean() const noexcept`, `double sd() const noexcept`: μ and σ |
| `variance` | `double variance() const noexcept`: σ² |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: e^(−z²/2) / (σ√(2π)), z = (x − μ)/σ; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: Φ(z) = P(X ≤ x) |
| `sf` | `double sf(double x) const noexcept`: 1 − Φ(z), on its own |
| `quantile` | `double quantile(double p) const noexcept`: x with `cdf(x)` = p; 0 and 1 give −∞ and +∞ |
| `isf` | `double isf(double q) const noexcept`: x with `sf(x)` = q |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Every function in constant time.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::normal z;
    println("{:.6f} {:.6f}", z.cdf(1.96), z.quantile(0.975));
    println("{:.6e} {:.6f}", z.sf(30), z.isf(1e-300));
    math::normal height(175, 7);
    println("{:.4f}", height.cdf(190) - height.cdf(160));
    math::random rng(42);
    double sum = 0;
    for (int i : range(10000)) {
        sum += height.sample(rng);
    }
    println("{:.1f}", sum / 10000);
}
```

Output:

```text
0.975002 1.959964
4.906714e-198 37.047096
0.9679
175.0
```

## See also

- [lognormal](lognormal.md): e^X of a normal X
- [erf_inv](erf_inv.md), [erfc_inv](erfc_inv.md)
- [random](random/README.md): `next_normal`
- [t_test](t_test.md)
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
