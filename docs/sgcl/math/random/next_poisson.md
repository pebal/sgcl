[sgcl](../../README.md) › [math](../README.md) › [random](README.md)

# sgcl::math::random::next_poisson

```cpp
uint64_t next_poisson(double mean);
```

A Poisson variate of the mean: the number of events in a unit of time of a process with `mean` events a unit, the
arrivals of a load test, the faults of a simulation. Below a mean of 10, Knuth's method: uniform variates multiplied
until the product falls under e^-mean, mean + 1 of them on the average. From 10 up, the transformed rejection with
squeeze of W. Hörmann, "The transformed rejection method for generating Poisson random variables" (1992), its
algorithm PTRS with the constants of its Table 1: a try takes two uniform variates and is kept with probability
1/(1.1239 + 1.1328/(b - 3.4)), b = 0.931 + 2.53 √mean, so a variate takes 1.33 tries on the average at a mean of
10, 1.17 at 100 and 1.12 for the largest means; a try the squeeze does not settle costs two logarithms. The
constants of a mean (its exponential below 10, its root and logarithm from 10) are kept in the generator until the
mean changes: draws of one distribution one after another compute them once. Go's standard library has none; C++'s
`std::poisson_distribution` is the same distribution, other numbers.

## Parameters

| Parameter | Description |
|---|---|
| `mean` | the mean, 0 to 2^62 |

## Return value

The number of events.

## Complexity

Constant on the average: mean + 1 uniform variates below a mean of 10, at most 2.66 from 10.

## Exceptions

- `domain_error` when `mean` is negative, NaN or past 2^62.

## Notes

The preprint's algorithm box adds 0.43 to the mean where its Table 1 adds 0.445; with 0.43 the drawn density passes
its bound at every mean from 10 to past 1000 (most, by 0.0058, at 14.05) and the squeeze accepts above it between
means of about 17 and 58 (most, by 0.0040, at 28.45), so the draw takes the table's 0.445, with which both hold for
every mean from 10. Its acceptance test is computed in a form that keeps its precision up to a mean of
2^62, where the box's form would subtract terms of mean·ln mean.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <cmath>

using namespace sgcl;

int main() {
    math::random r(42);
    double sum = 0;
    for (int i : range(100000)) {
        sum += double(r.next_poisson(3.5));
    }
    println("{}", std::abs(sum / 100000 - 3.5) < 0.05);
    println("{}", r.next_poisson(0));
}
```

Output:

```text
true
0
```

## See also

- [next_binomial](next_binomial.md), [next_exponential](next_exponential.md)
- [sgcl::math::random](README.md)
