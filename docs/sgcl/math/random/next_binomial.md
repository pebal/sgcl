[sgcl](../../README.md) › [math](../README.md) › [random](README.md)

# sgcl::math::random::next_binomial

```cpp
uint64_t next_binomial(uint64_t n, double p);
```

A binomial variate: the successes of `n` independent trials of probability `p` each, the requests of a batch that
fail, the replicas of a write that answer. While n·min(p, 1 - p) is below 10, inversion (a walk up the
distribution from 0); from there, Hörmann's transformed rejection (BTRS, 1993), which Python's
`random.binomialvariate` takes too: a constant number of draws on the average. A `p` past one half is drawn as the
failures of `1 - p`. The constants of `n` and `p` (a power, or logarithms and gamma functions) are kept in the
generator until either changes, as NumPy keeps its binomial's: draws of one distribution one after another compute
them once.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the trials |
| `p` | the probability of a success, 0 to 1 |

## Return value

The successes, 0 to `n`.

## Complexity

Constant on the average.

## Exceptions

- `domain_error` when `p` is outside `[0, 1]` or NaN.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <cmath>

using namespace sgcl;

int main() {
    math::random r(7);
    double sum = 0;
    for (int i : range(100000)) {
        sum += double(r.next_binomial(1000, 0.3));
    }
    println("{}", std::abs(sum / 100000 - 300) < 0.5);
    println("{} {}", r.next_binomial(10, 0), r.next_binomial(10, 1));
}
```

Output:

```text
true
0 10
```

## See also

- [next_poisson](next_poisson.md)
- [sgcl::math::random](README.md)
