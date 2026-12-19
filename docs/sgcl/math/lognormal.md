[sgcl](../README.md) › [math](README.md)

# sgcl::math::lognormal

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class lognormal {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::lognormal` is the distribution of e^X for X normal of mean μ and standard deviation σ: positive values
whose logarithm is normal — incomes, sizes of files, latencies, products of many factors. μ and σ are the logarithm's,
not the variable's: the median is e^μ. scipy's `stats.lognorm(s=σ, scale=e^μ)`, gonum's `distuv.LogNormal`.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain, NaN or infinite is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions never throw and allocate nothing.
- **Each tail on its own.** `sf(x)` = 1 − `cdf(x)` is computed directly, so a tail far out keeps its relative
  precision, and `isf(q)` is the inverse of `sf`: `quantile(1e-300)` and `isf(1e-300)` are both to full precision.
- **Outside the support** the density is 0 (`log_pdf` −infinity) and `cdf` is 0 or 1. A probability outside [0, 1] or
  NaN given to `quantile` or `isf` gives NaN.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 4ε·κ
  relative, κ = |x| f(x) / F the condition of F at x; the density within 1e-13 + 4ε·|x (ln f)′(x)|; `quantile` and
  `isf` within 1e-12 relative over the tested parameters.

## How it works

Through the [normal](normal.md) of ln x: `cdf` and `sf` are Φ and its complement at (ln x − μ)/σ, `quantile` and `isf`
e^(μ + σz) of the standard normal's. `sample` is e^(μ + σ·`next_normal()`).

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit lognormal(double mu = 0, double sigma = 1)`: μ finite, σ above 0 and finite |
| `mu`, `sigma` | `double mu() const noexcept`, `double sigma() const noexcept`: the parameters |
| `mean` | `double mean() const noexcept`: e^(μ + σ²/2) |
| `variance` | `double variance() const noexcept`: (e^σ² − 1) e^(2μ + σ²) |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: e^(−z²/2) / (xσ√(2π)), z = (ln x − μ)/σ, for x > 0; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: Φ(z) for x > 0, 0 below |
| `sf` | `double sf(double x) const noexcept`: 1 − Φ(z), on its own |
| `quantile` | `double quantile(double p) const noexcept`: e^(μ + σΦ⁻¹(p)) |
| `isf` | `double isf(double q) const noexcept`: x with `sf(x)` = q |
| `sample` | `double sample(random& r) const noexcept`: e^(μ + σ·z) of a normal draw from `r` |

## Complexity

Every function in constant time.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::lognormal latency(3, 0.5);  // ln of the milliseconds: mean 3, sd 0.5
    println("median {:.3f} mean {:.3f}", latency.quantile(0.5), latency.mean());
    println("p99 {:.3f}", latency.quantile(0.99));
    println("{:.6f}", latency.sf(100));
}
```

Output:

```text
median 20.086 mean 22.760
p99 64.275
0.000663
```

## See also

- [normal](normal.md)
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
