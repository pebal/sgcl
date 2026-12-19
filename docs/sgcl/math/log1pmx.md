[sgcl](../README.md) › [math](README.md)

# sgcl::math::log1pmx

```cpp
double log1pmx(double x) noexcept;
```

ln(1 + x) − x for x > −1, within 2 ulp: near 0 the two terms cancel (at x = 1e-8 each is about 1e-8 and their
difference −5e-17), and `std::log1p(x) - x` loses half of their digits. The tails of the gamma, Poisson and
binomial distributions are made of it. −1 gives −infinity; below −1, or NaN, NaN. scipy's `special.log1pmx`. The
header is `sgcl/math/special.h`.

## How it works

For x in [−0.57, 1.3] the series of 2 atanh in y = x / (2 + x), −x·y + 2y Σ y^2k / (2k + 1), its terms while they
count (8 to 22 of them, two chains); elsewhere `log1p(x) − x`, where nothing cancels. No allocation.

## Parameters

| Parameter | Description |
|---|---|
| `x` | the argument, above −1 |

## Return value

ln(1 + x) − x.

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
    println("{:.17g}", math::log1pmx(1e-8));
    println("{:.17g}", std::log1p(1e-8) - 1e-8);
    println("{:.17g}", math::log1pmx(3));
}
```

Output:

```text
-4.9999999666666676e-17
-4.9999999188757951e-17
-1.6137056388801094
```

## See also

- [README: math](README.md)
