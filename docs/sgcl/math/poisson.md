[sgcl](../README.md) › [math](README.md)

# sgcl::math::poisson

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class poisson {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::poisson` is the Poisson distribution of a mean λ: the number of events in a unit of time of a process of
rate λ — arrivals, failures, decays. λ goes up to 2^62. scipy's `stats.poisson`, gonum's `distuv.Poisson`.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions allocate nothing.
- **Counts are `uint64_t`.** `cdf(k)` is P(X ≤ k) and `sf(k)` is P(X > k), computed on its own so that a far tail
  keeps its relative precision. `quantile(p)` is the least k with `cdf(k)` ≥ p and `isf(q)` the least k with `sf(k)` ≤
  q; a probability outside [0, 1] or NaN gives `UINT64_MAX`, a count no answer has.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 8ε·p
  ∂F/∂p / F relative, `pmf` within 1e-13 + 4ε·|ln pmf|. `quantile(1)` is `UINT64_MAX` too, since no finite count has a
  `cdf` of 1, and so is `isf(0)`.

## How it works

`pmf` in Loader's form (Stirling's correction and the deviance), `cdf` and `sf` the incomplete gamma functions
[gamma_q](gamma_q.md) and [gamma_p](gamma_p.md) of (k + 1, λ). `quantile` and `isf` start at the normal approximation,
bracket by doubling and bisect: O(log λ) evaluations. `sample` is the `next_poisson(mean)` of the
[random](random/README.md) given.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `explicit poisson(double mean)`: λ above 0, at most 2^62 |
| `mean` | `double mean() const noexcept`: λ |
| `variance` | `double variance() const noexcept`: λ |
| `pmf`, `log_pmf` | `double pmf(uint64_t k) const noexcept`: λ^k e^(−λ) / k!; `log_pmf` its logarithm |
| `cdf` | `double cdf(uint64_t k) const noexcept`: P(X ≤ k) |
| `sf` | `double sf(uint64_t k) const noexcept`: P(X > k), on its own |
| `quantile` | `uint64_t quantile(double p) const noexcept`: the least k with `cdf(k)` ≥ p |
| `isf` | `uint64_t isf(double q) const noexcept`: the least k with `sf(k)` ≤ q |
| `sample` | `uint64_t sample(random& r) const`: a draw from `r`; it throws nothing, the parameter having been checked |

## Complexity

`pmf`, `cdf` and `sf` in constant time; `quantile` and `isf` O(log λ) evaluations.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::poisson calls(4.2);  // calls a minute
    println("{:.6f} {:.6f}", calls.pmf(0), calls.sf(9));
    println("{} {}", calls.quantile(0.5), calls.isf(0.001));
    println("{}", calls.quantile(1) == UINT64_MAX);
}
```

Output:

```text
0.014996 0.011127
4 12
true
```

## See also

- [exponential](exponential.md): the waits between the events
- [binomial](binomial.md)
- [random](random/README.md): `next_poisson`
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
