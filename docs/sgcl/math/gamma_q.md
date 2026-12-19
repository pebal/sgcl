[sgcl](../README.md) › [math](README.md)

# sgcl::math::gamma_q

```cpp
double gamma_q(double a, double x) noexcept;
```

The regularized upper incomplete gamma function Q(a, x) = Γ(a, x) / Γ(a) = 1 − P(a, x), for a > 0 and x ≥ 0, computed
on its own: where P is near 1, Q keeps its relative precision — Q(1, 700) is e^−700, 9.86e-305 — where 1 −
[gamma_p](gamma_p.md) would be 0. scipy's `gammaincc`, the survival function of the gamma and χ² distributions.
Outside the domain, or for NaN, NaN. The accuracy and the method are [gamma_p](gamma_p.md)'s. The header is
`sgcl/math/special.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the shape, above 0 |
| `x` | the point, at or above 0 |

## Return value

Q(a, x).

## Complexity

Constant ([gamma_p](gamma_p.md)).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{:.6e} {:.6e}", math::gamma_q(1, 700), 1 - math::gamma_p(1, 700));
    println("{:.15f}", math::gamma_q(3, 2) + math::gamma_p(3, 2));
}
```

Output:

```text
9.859677e-305 0.000000e+00
1.000000000000000
```

## See also

- [gamma_p](gamma_p.md)
- [gamma_q_inv](gamma_q_inv.md)
- [README: math](README.md)
