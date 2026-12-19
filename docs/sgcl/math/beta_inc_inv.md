[sgcl](../README.md) › [math](README.md)

# sgcl::math::beta_inc_inv

```cpp
double beta_inc_inv(double a, double b, double p) noexcept;
```

The x with I_x(a, b) = p, for a, b > 0 and p in [0, 1]: the quantile of the beta distribution, scipy's `betaincinv`.
I at the result is within [beta_inc](beta_inc.md)'s bound of p, and the root within 16ε + 2 · bound / κ relative; a
root among the subnormal doubles (below 2.2e-308) within the larger of that and one of their spacings, 4.9e-324, which
is more than 1e-12 of the root below 4.9e-312; where p is itself subnormal, within the larger of those and
2 · 4.9e-324 / (a p) relative, p's own spacing carried to the root; a root below the least double is 0. p = 0 gives 0
and p = 1 gives 1; outside the domain, or NaN, NaN. The header is `sgcl/math/special.h`.

## How it works

A start (Abramowitz and Stegun 26.5.22, the leading power of a tail), then Halley's iteration inside a bracket that
bisection keeps, on the smaller of x and 1 − x so that a root near 1 keeps its digits, at most 300 steps. No
allocation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the shapes, above 0 |
| `p` | the probability, in [0, 1] |

## Return value

x.

## Complexity

Constant: at most 300 steps, each an evaluation of I and its density.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    double x = math::beta_inc_inv(2, 5, 0.5);
    println("{:.12f} {:.15f}", x, math::beta_inc(2, 5, x));
}
```

Output:

```text
0.264449983296 0.500000000000000
```

## See also

- [beta_inc](beta_inc.md)
- [beta_dist](beta_dist.md): its quantile and isf
- [README: math](README.md)
