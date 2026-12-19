[sgcl](../README.md) › [math](README.md)

# sgcl::math::gamma_p_inv

```cpp
double gamma_p_inv(double a, double p) noexcept;
```

The x with P(a, x) = p, for a > 0 and p in [0, 1]: the quantile of the standard gamma distribution of shape a,
scipy's `gammaincinv`. P(a, x) at the result is within [gamma_p](gamma_p.md)'s bound of p, and the root within 16ε +
2 · bound / κ relative (κ the condition of P at the root); a root among the subnormal doubles (below 2.2e-308) within
the larger of that and one of their spacings, 4.9e-324, which is more than 1e-12 of the root below 4.9e-312; where p
is itself subnormal, within the larger of those and 2 · 4.9e-324 / (a p) relative, p's own spacing carried to the
root (15 % at `gamma_p_inv(1.1, 3e-323)`); a root below the least double is 0. p = 1 gives infinity; outside the
domain, or NaN, NaN. The header is `sgcl/math/special.h`.

## How it works

A start (Wilson and Hilferty's cube-root normal approximation, the leading power of the tail for small p), then
Halley's iteration inside a bracket that bisection keeps, at most 200 steps; below 1e-3 Newton's on the tail's
logarithm (in ln x for a < 1), so tiny tails converge as fast. No allocation; a few evaluations of P typically.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the shape, above 0 |
| `p` | the probability, in [0, 1] |

## Return value

x.

## Complexity

Constant: at most 200 steps, each an evaluation of P and its density.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    double x = math::gamma_p_inv(3, 0.95);
    println("{:.12f} {:.15f}", x, math::gamma_p(3, x));
    println("{:.6e}", math::gamma_p_inv(0.5, 1e-20));
}
```

Output:

```text
6.295793621872 0.950000000000000
7.853982e-41
```

## See also

- [gamma_q_inv](gamma_q_inv.md): the upper tail's inverse
- [gamma_dist](gamma_dist.md): its quantile with a scale
- [README: math](README.md)
