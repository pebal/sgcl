[sgcl](../README.md) › [math](README.md)

# sgcl::math::erfc_inv

```cpp
double erfc_inv(double x) noexcept;
```

The inverse complementary error function: the y with erfc(y) = x, for x in [0, 2]; 0 gives +infinity, 2 gives
−infinity, anything outside and NaN give NaN. The small values of x, down to the least subnormal double, are at full
precision, which erf_inv(1 − x) cannot give: 1 − 1e-300 is 1. Within 4 ulp of the exact value (tests against mpmath
at 50 digits). The header is `sgcl/math/special.h`.

## How it works

The rational functions of [erf_inv](erf_inv.md): the center for x near 1, the tails in √(−ln x) for small x (and
2 − x near 2). No iteration, no allocation.

## Parameters

| Parameter | Description |
|---|---|
| `x` | the value of erfc, in [0, 2] |

## Return value

erfc⁻¹(x).

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    for (double x : {1.0, 1e-10, 1e-300}) {
        double y = math::erfc_inv(x);
        println("{:.17g} {:.6g}", y, std::erfc(y));
    }
}
```

Output:

```text
0 1
4.5728249673894847 1e-10
26.20946996051612 1e-300
```

## See also

- [erf_inv](erf_inv.md)
- [README: math](README.md)
