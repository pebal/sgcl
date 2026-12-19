[sgcl](../README.md) › [math](README.md)

# sgcl::math::student_t

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class student_t {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::student_t` is Student's t distribution of df degrees of freedom: the distribution of a mean standardized
by the sample's own deviation, the statistic of [t_test](t_test.md). Heavier tails than the normal's, the normal
itself as df grows. scipy's `stats.t`, gonum's `distuv.StudentsT`. df may be any positive number.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters. The mean is NaN for df ≤ 1; the variance is infinite for 1 <
  df ≤ 2 and NaN for df ≤ 1.
- **The far tails** hold these bounds out to the largest double, a subnormal result within the larger of them and one
  spacing, 4.9e-324: `cdf(-1e300)` of df = 1 is 3.18e-301. `quantile` is −infinity (and `isf` +infinity) only where the
  quantile lies beyond the largest double, 1.8e308: for df = 1 below p = 1.77e-309, for df = 0.5 below 2.4e-155, for
  df = 0.1 below 6.2e-32; from df = 1.05 up every positive p has a finite quantile.

## How it works

`cdf` and `sf` through [beta_inc](beta_inc.md) at df/(df + x²), the smaller tail computed directly, so a large df
(1e10) keeps its digits; `quantile` and `isf` through [beta_inc_inv](beta_inc_inv.md). Where df/(df + x²) falls below
2^-1024 = 5.6e-309 (the quantile's root below 2^-1023; x² itself passes the doubles from |x| = 1.3e154), that variable
has lost more than two units of its digits, or is 0, and both directions take the tail's leading term instead,
P(T ≤ −|x|) = (df/x²)^(df/2) / (df B(df/2, ½)): its next term is that variable times the first, so it is exact to
rounding there. It is formed as m·2^e, so only its last step rounds into the subnormals: measured within 3 units in the
last place (the quantile for df from 0.5; below, its condition 1/df multiplies that), a subnormal `cdf` within 2
spacings (a logarithm near −708 would carry hundreds). The quantile reaches it from p = 3.4e-155 down for df = 1, from
2.8e-309 for df = 2, never from df = 2.1 up. No allocation. `sample` is Z/√(V/df) of a normal draw and a χ² draw.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit student_t(double df)`: df above 0 and finite |
| `df` | `double df() const noexcept`: the degrees of freedom |
| `mean` | `double mean() const noexcept`: 0, NaN for df ≤ 1 |
| `variance` | `double variance() const noexcept`: df/(df − 2) for df > 2 |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: Γ((df + 1)/2) / (√(df π) Γ(df/2)) · (1 + x²/df)^(−(df + 1)/2); `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: P(T ≤ x) |
| `sf` | `double sf(double x) const noexcept`: P(T > x), on its own |
| `quantile` | `double quantile(double p) const noexcept`: x with `cdf(x)` = p |
| `isf` | `double isf(double q) const noexcept`: x with `sf(x)` = q |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Constant ([beta_inc](beta_inc.md) and its inverse are bounded).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::student_t t(10);
    println("{:.6f}", t.isf(0.025));  // the two-sided 95 % critical value
    println("{:.6f}", 2 * t.sf(2.5));
    println("{:.6f} {:.6f}", math::student_t(1e10).isf(0.025), math::normal().isf(0.025));
}
```

Output:

```text
2.228139
0.031447
1.959964 1.959964
```

## See also

- [t_test](t_test.md)
- [normal](normal.md)
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
