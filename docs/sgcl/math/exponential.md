[sgcl](../README.md) › [math](README.md)

# sgcl::math::exponential

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class exponential {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::exponential` is the exponential distribution of a rate λ: the waiting time to the next event of a process
with λ events a unit of time, memoryless. The mean is 1/λ. scipy's `stats.expon(scale=1/λ)`, gonum's
`distuv.Exponential`; the default rate is 1.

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

Closed forms: `cdf` is 1 − e^(−λx) by `expm1`, exact for small x, `sf` e^(−λx); `quantile` −ln(1 − p)/λ by `log1p` and
`isf` −ln(q)/λ. `sample` is the `next_exponential(rate)` of the [random](random/README.md) given.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit exponential(double rate = 1)`: λ above 0 and finite |
| `rate` | `double rate() const noexcept`: λ |
| `mean` | `double mean() const noexcept`: 1/λ |
| `variance` | `double variance() const noexcept`: 1/λ² |
| `pdf`, `log_pdf` | `double pdf(double x) const noexcept`: λe^(−λx) for x ≥ 0; `log_pdf` its logarithm, computed directly |
| `cdf` | `double cdf(double x) const noexcept`: 1 − e^(−λx) |
| `sf` | `double sf(double x) const noexcept`: e^(−λx), on its own |
| `quantile` | `double quantile(double p) const noexcept`: −ln(1 − p)/λ |
| `isf` | `double isf(double q) const noexcept`: −ln(q)/λ |
| `sample` | `double sample(random& r) const noexcept`: a draw from `r` |

## Complexity

Every function in constant time.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::exponential wait(0.5);  // half an event a minute
    println("{:.6f}", wait.sf(4));  // no event for four minutes
    println("{:.6f} {:.6f}", wait.quantile(0.5), wait.mean());
    println("{:.6e}", wait.cdf(1e-12));
}
```

Output:

```text
0.135335
1.386294 2.000000
5.000000e-13
```

## See also

- [poisson](poisson.md): the counts of the same process
- [gamma_dist](gamma_dist.md): the wait for the k-th event
- [random](random/README.md): `next_exponential`
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
