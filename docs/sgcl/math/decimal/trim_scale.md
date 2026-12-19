[sgcl](../../README.md) › [math](../README.md) › [decimal](README.md)

# sgcl::math::decimal::trim_scale

```cpp
decimal trim_scale() const noexcept;
```

The value at the smallest scale not below zero that holds it exactly, PostgreSQL's `trim_scale`: `1.500` is `1.5`,
`2.00` is `2`, `0.000` is `0`, and `1.5e+3` (scale −2) is `1500` at scale 0. Equal values give
[identical](identical.md) results, whatever scales they were written at. NaN and the infinities are themselves.

## Parameters

None.

## Return value

The value at its fewest places, never at a negative scale.

## Complexity

Within `int64_t`, a division by ten on the processor's numbers for each zero. Past it, the zeros are counted by squared powers of ten — 10,
100, 10^4, … while they divide, then back down — about 2·log2 k divisions of the unscaled part for k zeros, never
more zeros than its trailing zero bits, not a pass over it for every few zeros.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{} {} {} {}", math::decimal("1.500").trim_scale(), math::decimal("2.00").trim_scale(),
            math::decimal("0.000").trim_scale(), math::decimal("1.5e3").trim_scale().scale());
    println(math::decimal("1.50").trim_scale().identical(math::decimal("1.5000").trim_scale()));
}
```

Output:

```text
1.5 2 0 0
true
```

## See also

- [rescale](rescale.md): a value at a scale given
- [identical](identical.md): the same scale as well as the same value
- [sgcl::math::decimal](README.md)
