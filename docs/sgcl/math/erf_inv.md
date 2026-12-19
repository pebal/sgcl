[sgcl](../README.md) › [math](README.md)

# sgcl::math::erf_inv

```cpp
double erf_inv(double x) noexcept;
```

The inverse error function: the y with erf(y) = x, for x in [−1, 1]; ±1 give ±infinity, anything outside the interval
and NaN give NaN. Within 4 ulp of the exact value (tests against mpmath at 50 digits). The header is
`sgcl/math/special.h`; `<cmath>` has `erf`, not its inverse.

## How it works

Three rational functions in the layout of Wichura's AS 241, their coefficients fitted for the library (to 7.6e-17
relative): one in the center, |x| ≤ 0.85, and two in √(−ln) of the distance to ±1 in the tails. No iteration and no
allocation: a few nanoseconds a call. Near ±1 the distance 1 − |x| is rounded to the doubles' spacing there; a value
that close to 1 is better given to [erfc_inv](erfc_inv.md) as 1 − x exactly.

## Parameters

| Parameter | Description |
|---|---|
| `x` | the value of erf, in [−1, 1] |

## Return value

erf⁻¹(x).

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
    for (double x : {0.0, 0.5, -0.9, 0.999999}) {
        double y = math::erf_inv(x);
        println("{:.17g} {:.17g}", y, std::erf(y));
    }
    println("{} {}", math::erf_inv(1), math::erf_inv(2));
}
```

Output:

```text
0 0
0.47693627620446977 0.49999999999999978
-1.163087153676674 -0.90000000000000002
3.4589107372754988 0.99999899999999997
inf nan
```

## See also

- [erfc_inv](erfc_inv.md): the inverse of the complement, for values near 1
- [normal](normal.md): its quantile, √2 · erf⁻¹(2p − 1) in its tails' precision
- [README: math](README.md)
