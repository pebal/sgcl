[sgcl](../README.md) › [math](README.md)

# sgcl::math::log_beta

```cpp
double log_beta(double a, double b) noexcept;
```

ln B(a, b) = ln Γ(a) + ln Γ(b) − ln Γ(a + b), for a, b > 0, without the cancellation of the three terms when a or b is
large, where each of them is far larger than their sum. Within 4e-15 relative (absolute near 0). An infinite shape
gives −infinity; a shape at or below 0, or NaN, NaN. scipy's `betaln`. The header is `sgcl/math/special.h`.

## How it works

Both shapes below 10: the three logarithms of Γ. Both at least 10: Stirling's form with its correction terms, the
ratios a/(a + b) and b/(a + b) through `log1p`. One large and one small: ln Γ of the small one and the large ones'
difference by Stirling's correction. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the shapes, above 0 |

## Return value

ln B(a, b).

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
    println("{:.15f}", math::log_beta(2, 3));     // ln(1/12)
    println("{:.15f}", std::log(1.0 / 12));
    println("{:.10f}", math::log_beta(1e10, 1e10));
}
```

Output:

```text
-2.484906649788000
-2.484906649788000
-13862943621.4463195801
```

## See also

- [beta_inc](beta_inc.md)
- [README: math](README.md)
