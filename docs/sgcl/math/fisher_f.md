[sgcl](../README.md) › [math](README.md)

# sgcl::math::fisher_f

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class fisher_f {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::fisher_f` is Fisher's F distribution of df1 and df2 degrees of freedom: the ratio of two χ² variables
each divided by its degrees, the distribution of the statistic of an analysis of variance and of the ratio of two
sample variances. scipy's `stats.f`, gonum's `distuv.F`.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters. The mean is NaN for df2 ≤ 2, the variance NaN for df2 ≤ 4.

## How it works

`cdf` and `sf` through [beta_inc](beta_inc.md) at df1·x/(df1·x + df2), `quantile` and `isf` through
[beta_inc_inv](beta_inc_inv.md) as (df2/df1)·u/(1 − u) of its root u. Where u or 1 − u falls below the least normal
double, 2.2e-308 (its digits lost, or 0), or df1·x passes the doubles, the side that small is taken in logarithms
instead: its tail by the leading term, I_u(a, b) = u^a S / (a B(a, b)) with a = df1/2, b = df2/2 (the other side's
shapes for 1 − u) and S the series in b·u, which is 1 to the last digit unless b passes 1e290; the quantile from the
root of that equation in ln u. So in those far tails the quantile, the cdf and the sf are given to the bounds above,
0 or infinity only where they lie past the doubles: `fisher_f(1, 1e10).quantile(1e-153)` is 1.5707963268734e-306,
`fisher_f(4, 1).sf(1e308)` is 7.5e-155. Not caught: [beta_inc_inv](beta_inc_inv.md)'s root near 1 at a very large
first shape loses digits, so `isf` far out at a very large df2 can be far off: `fisher_f(2, 1e200).isf(1e-173)` is
477.6 for 398.35, `fisher_f(2, 1e10).isf(1e-62)` 1.5e-8 relative off, while df2 = 1e100 is right at both; it holds
until beta_inc_inv's iteration near 1 keeps 1 − u's digits at such a shape (DESIGN 1634). No allocation. `sample` is
the ratio of two χ² draws, each over its degrees.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `fisher_f(double df1, double df2)`: both above 0 and finite |
| `df1`, `df2` | `double df1() const noexcept`, `double df2() const noexcept`: the degrees of freedom |
| `mean` | `double mean() const noexcept`: df2/(df2 − 2), NaN for df2 ≤ 2 |
| `variance` | `double variance() const noexcept`: 2·df2²(df1 + df2 − 2) / (df1(df2 − 2)²(df2 − 4)), NaN for df2 ≤ 4 |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: the density of the ratio, for x ≥ 0; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: P(F ≤ x) |
| `sf` | `double sf(double x) const noexcept`: P(F > x), on its own |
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
    math::fisher_f f(2, 10);
    println("{:.6f}", f.isf(0.05));
    println("{:.6f}", f.sf(4.5));
    println("{:.6f}", f.mean());
}
```

Output:

```text
4.102821
0.040386
1.250000
```

## See also

- [chi_squared](chi_squared.md)
- [student_t](student_t.md): t² is F(1, df)
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
