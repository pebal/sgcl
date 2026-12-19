[sgcl](../README.md) › [math](README.md)

# sgcl::math::ks_test

```cpp
test_result ks_test(span<const double> a, const function<double(double)>& cdf);    // (1)
test_result ks_test(span<const double> a, span<const double> b);                   // (2)
```

The Kolmogorov–Smirnov tests, two-sided, scipy's `kstest` and `ks_2samp`: whether a sample comes from a given
continuous distribution, or two samples from the same one, by the largest distance D between distribution
functions. The header is `sgcl/math/hypothesis.h`.

1. One sample against a distribution function F: D = sup |F_n − F|, F_n the sample's empirical function.
2. Two samples: D = sup |F_a − F_b|. Tied values are taken together in D; the p-value is that of a sample without
   ties, conservative when there are some.

- (1–2) An empty sample or a NaN anywhere (in a sample, or from `cdf`) gives NaN; `df` is 0.

## How it works

(1) sorts a copy of the sample (8 bytes a value) and calls `cdf` once a value. The p-value for n ≤ 140 is exact, from
the distribution of D by Marsaglia, Tsang and Wang's matrix form (a power of a matrix of 2k − 1 rows, k = ⌊nD⌋ + 1),
unless Smirnov's one-sided tail doubled is below 1e-8 or D ≥ ½, where that tail is used (exact from D = ½ on). Past
140 values it is Kolmogorov's limit at (√n + 0.12 + 0.11/√n)·D (Stephens: within 2.2 % of the exact p-value over
n = 141 … 10^6) while that is at least 1e-3, and below it the doubled Smirnov tail, O(n) terms, high by a fraction
about p itself.

(2) sorts copies of both samples (8 bytes a value) and merges them for D. While n·m ≤ 10^6 the p-value is exact: the
probability that a random lattice path from (0, 0) to (n, m) leaves the band D defines (Hodges), counted as
probabilities in one row of m + 1 doubles, O(nm) time. Past it, the one-sample p-value at nm/(n + m) values, as
scipy's asymptotic method.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the samples |
| `cdf` | the distribution function tested against, F(x); a lambda or a distribution's `cdf` |

## Return value

The [test_result](test_result.md): D and the p-value.

## Complexity

- (1) O(n log n) for the sort and n calls of `cdf`; the exact p-value O(k³ log n) for n ≤ 140.
- (2) O((n + m) log(n + m)), and O(nm) for the exact p-value while nm ≤ 10^6.

## Exceptions

- (1) What `cdf` throws; nothing is left behind.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::random rng(7);
    math::normal z;
    math::exponential e;
    vector<double> normals, exps;
    for (int i : range(200)) {
        normals.push_back(z.sample(rng));
        exps.push_back(e.sample(rng));
    }
    auto fit = math::ks_test(normals, [&](double x) { return z.cdf(x); });
    auto misfit = math::ks_test(exps, [&](double x) { return z.cdf(x); });
    auto two = math::ks_test(normals, exps);
    println("{:.4f} {:.4f}", fit.statistic, fit.p_value);
    println("{:.4f} {:.3e}", misfit.statistic, misfit.p_value);
    println("{:.4f} {:.3e}", two.statistic, two.p_value);
}
```

Output:

```text
0.0491 0.7112
0.5022 3.418e-47
0.4800 3.133e-21
```

## See also

- [mann_whitney](mann_whitney.md)
- [README: math](README.md)
