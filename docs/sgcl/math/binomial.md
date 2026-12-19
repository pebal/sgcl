[sgcl](../README.md) › [math](README.md)

# sgcl::math::binomial

```cpp
#include <sgcl/math/distributions.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class binomial {
    public:
        using families = sgcl::families<family::distribution>;
    };
}
```

`sgcl::math::binomial` is the binomial distribution of n trials of a probability p each: the number of successes, from
0 to n. n goes up to 2^53, where every count is a double exactly. scipy's `stats.binom`, gonum's `distuv.Binomial`.

## Rules

- **A value of its parameters**, checked once in the constructor: a parameter outside its domain is
  `invalid_argument`. A copy is a copy, and it lives anywhere. The functions allocate nothing.
- **Counts are `uint64_t`.** `cdf(k)` is P(X ≤ k) and `sf(k)` is P(X > k), computed on its own so that a far tail
  keeps its relative precision. `quantile(p)` is the least k with `cdf(k)` ≥ p and `isf(q)` the least k with `sf(k)` ≤
  q; a probability outside [0, 1] or NaN gives `UINT64_MAX`, a count no answer has.
- **Accuracy** (against mpmath at 50 digits; tests `Distributions.*`): `cdf` and `sf` within 1e-13 + 4ε·|ln F| + 8ε·p
  ∂F/∂p / F relative, `pmf` within 1e-13 + 4ε·|ln pmf|. Measured to n = 2^53 at the median, ±1 and ±5 standard
  deviations.

## How it works

`pmf` is Loader's saddle-point form, Stirling's corrections and the deviance k ln(k/np) + np − k with k − np formed by
one fused multiply-add, so a count far from the mean of a large n keeps its digits. `cdf` and `sf` are the incomplete
beta function, [beta_inc](beta_inc.md) of (n − k, k + 1) at 1 − p and its complement: about half a microsecond even at
n = 2^53, by the uniform expansion of two large shapes. `quantile` and `isf` start at the normal approximation and
bracket by doubling, then bisect: O(log n) evaluations of `cdf`. `sample` is the `next_binomial(n, p)` of the
[random](random/README.md) given.

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | `binomial(uint64_t n, double p)`: n at most 2^53, p in [0, 1] |
| `trials`, `probability` | `uint64_t trials() const noexcept`, `double probability() const noexcept`: n and p |
| `mean` | `double mean() const noexcept`: np |
| `variance` | `double variance() const noexcept`: np(1 − p) |
| `pmf`, `log_pmf` | `double pmf(uint64_t k) const noexcept`: P(X = k), 0 past n; `log_pmf` its logarithm |
| `cdf` | `double cdf(uint64_t k) const noexcept`: P(X ≤ k) |
| `sf` | `double sf(uint64_t k) const noexcept`: P(X > k), on its own |
| `quantile` | `uint64_t quantile(double p) const noexcept`: the least k with `cdf(k)` ≥ p |
| `isf` | `uint64_t isf(double q) const noexcept`: the least k with `sf(k)` ≤ q |
| `sample` | `uint64_t sample(random& r) const`: a draw from `r`; it throws nothing, the parameters having been checked |

## Complexity

`pmf`, `cdf` and `sf` in constant time; `quantile` and `isf` O(log n) evaluations of `cdf` or `sf`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::binomial coin(100, 0.5);
    println("{:.6f}", coin.sf(59));  // 60 heads or more
    println("{:.6f} {}", coin.pmf(50), coin.quantile(0.975));
    math::binomial huge(uint64_t(1) << 53, 0.25);
    println("{:.6f}", huge.cdf(uint64_t(1) << 51));
}
```

Output:

```text
0.028444
0.079589 60
0.500000
```

## See also

- [beta_dist](beta_dist.md)
- [poisson](poisson.md): the limit of many trials of a small probability
- [random](random/README.md): `next_binomial`
- [family::distribution](family/distribution.md): the family of the distributions, and a function over any of them
- [README: math](README.md)
