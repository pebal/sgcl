[sgcl](../README.md) › [math](README.md)

# sgcl::math::gamma_q_inv

```cpp
double gamma_q_inv(double a, double q) noexcept;
```

The x with Q(a, x) = q, for a > 0 and q in [0, 1]: the upper tail's inverse without the loss of 1 − q, so a q of
1e-300 is solved to full precision where `gamma_p_inv(a, 1 - q)` would see 1. scipy's `gammainccinv`. q = 0 gives
infinity, q = 1 gives 0; outside the domain, or NaN, NaN. The accuracy and the method are
[gamma_p_inv](gamma_p_inv.md)'s. The header is `sgcl/math/special.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the shape, above 0 |
| `q` | the upper tail's probability, in [0, 1] |

## Return value

x.

## Complexity

Constant ([gamma_p_inv](gamma_p_inv.md)).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    double x = math::gamma_q_inv(2, 1e-300);
    println("{:.12f} {:.6e}", x, math::gamma_q(2, x));
}
```

Output:

```text
697.324211379353 1.000000e-300
```

## See also

- [gamma_p_inv](gamma_p_inv.md)
- [README: math](README.md)
