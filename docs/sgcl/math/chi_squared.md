[sgcl](../README.md) › [math](README.md)

# sgcl::math::chi_squared

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class chi_squared {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::chi_squared` is the χ² distribution of df degrees of freedom: the sum of the squares of df standard
normals, the distribution of the statistic of [chi_squared_test](chi_squared_test.md) and of a sample variance. df may
be any positive number, not only a whole one. scipy's `stats.chi2`, gonum's `distuv.ChiSquared`.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and `isf`
  within 1e-12 relative over the tested parameters. Where half the quantile, the root of the gamma of shape df/2, falls
  below 2^-1024 = 5.6e-309, the quantile comes from the tail's leading term, 2 (p Γ(1 + df/2))^(2/df), exact to rounding
  there and formed as m·2^e, so only its last step rounds: measured within 3 units in the last place for df from 0.6
  (below, its condition 2/df multiplies that), a subnormal quantile within 2 spacings of 4.9e-324, df = 2 correctly
  rounded; between 2^-1024 and 2.2e-308 it is twice the root, within the larger of 1e-12 relative and one spacing, and
  where p is itself subnormal within the larger of those and 2 · 4.9e-324 / (k p) relative, k = df/2, p's own spacing
  carried to the root. `cdf` and `sf` at an x whose half falls below 2^-1024 (df not 2) take P = (x/2)^(df/2) /
  Γ(1 + df/2) formed the same way (x/2 itself would lose digits, or be 0): measured within 2 units, a subnormal P within
  one spacing; `chi_squared(1).cdf(4.9e-324)` is 1.77e-162, and `chi_squared(2).cdf(x)` is x/2 correctly rounded.

## How it works

The [gamma_dist](gamma_dist.md) of shape df/2 and scale 2: `cdf` and `sf` are P and Q of (df/2, x/2), `quantile` and
`isf` their inverses times 2, the leading term of the Accuracy rule where x/2 or the root falls below 2^-1024, formed
as m·2^e (a logarithm near −708 would carry hundreds of spacings of a result there). `sample` is twice a gamma draw of
shape df/2.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit chi_squared(double df)`: df above 0 and finite |
| `df` | `double df() const noexcept`: the degrees of freedom |
| `mean` | `double mean() const noexcept`: df |
| `variance` | `double variance() const noexcept`: 2·df |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: x^(df/2−1) e^(−x/2) / (2^(df/2) Γ(df/2)) for x ≥ 0; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: P(df/2, x/2) |
| `sf` | `double sf(double x) const noexcept`: Q(df/2, x/2), on its own |
| `quantile` | `double quantile(double p) const noexcept`: 2P⁻¹(df/2, p) |
| `isf` | `double isf(double q) const noexcept`: 2Q⁻¹(df/2, q) |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Constant (the incomplete gamma functions are bounded).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::chi_squared c(3);
    println("{:.6f}", c.isf(0.05));  // the critical value at 5 %
    println("{:.6f}", c.sf(7.8));
    println("{:.6e}", math::chi_squared(10).sf(200));
}
```

Output:

```text
7.814728
0.050331
1.613931e-37
```

## See also

- [chi_squared_test](chi_squared_test.md), [chi_squared_independence](chi_squared_independence.md)
- [gamma_dist](gamma_dist.md)
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
