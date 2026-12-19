[sgcl](../README.md) › [math](README.md)

# sgcl::math::beta_dist

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class beta_dist {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::beta_dist` is the beta distribution of shapes a and b on [0, 1]: the distribution of a probability — the
conversion rate after a successes and b failures from a uniform prior is Beta(a + 1, b + 1). scipy's `stats.beta`,
gonum's `distuv.Beta`. Named `beta_dist` because `std::beta` is the function.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters. A quantile among the subnormal doubles (below 2.2e-308) is
  within the larger of that and one of their spacings, 4.9e-324, which is the larger below 4.9e-312; where p is itself
  subnormal, within the larger of those and 2 · 4.9e-324 / (a p) relative, p's own spacing carried to the quantile.

## How it works

`cdf` and `sf` are [beta_inc](beta_inc.md) of (a, b) at x and of (b, a) at 1 − x, `quantile` and `isf` its inverse
[beta_inc_inv](beta_inc_inv.md). `sample` is X/(X + Y) of two gamma draws of shapes a and b.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `beta_dist(double a, double b)`: a and b above 0 and finite |
| `a`, `b` | `double a() const noexcept`, `double b() const noexcept`: the shapes |
| `mean` | `double mean() const noexcept`: a/(a + b) |
| `variance` | `double variance() const noexcept`: ab / ((a + b)²(a + b + 1)) |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: x^(a−1)(1 − x)^(b−1) / B(a, b) on [0, 1]; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: I_x(a, b) |
| `sf` | `double sf(double x) const noexcept`: I_(1−x)(b, a), on its own |
| `quantile` | `double quantile(double p) const noexcept`: x with I_x(a, b) = p |
| `isf` | `double isf(double q) const noexcept`: x with `sf(x)` = q |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Constant: [beta_inc](beta_inc.md) and its inverse are bounded; `sample` takes a few draws on average.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // 42 conversions out of 1000 visits, a uniform prior
    math::beta_dist rate(43, 959);
    println("{:.5f} [{:.5f}, {:.5f}]", rate.mean(), rate.quantile(0.025), rate.quantile(0.975));
    println("{:.6f}", rate.sf(0.05));
}
```

Output:

```text
0.04291 [0.03126, 0.05629]
0.135591
```

## See also

- [beta_inc](beta_inc.md), [beta_inc_inv](beta_inc_inv.md)
- [binomial](binomial.md)
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
