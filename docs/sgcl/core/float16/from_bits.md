[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::float16::from_bits

```cpp
static constexpr float16 from_bits(uint16_t bits) noexcept;
```

The value whose 16 bits are `bits`: 1 sign bit, 5 exponent bits, 10 fraction bits. Every pattern is a value: the patterns of an all-ones
exponent are the infinities (fraction 0) and the NaNs.

## Parameters

| Parameter | Description |
|---|---|
| `bits` | the bits, as [bits](bits.md) gives them |

## Return value

The value.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/io.h>
#include <cmath>
#include <limits>

using namespace sgcl;

int main() {
    float16 one = float16::from_bits(0x3c00);
    float16 least = float16::from_bits(0x0001);   // the least subnormal: 2^-24
    float16 nan = float16::from_bits(0x7e00);
    println("{} {} {}", one, least, nan);
    println("{}", float(least) == 0x1p-24f);
}
```

Output:

```text
1 6e-08 nan
true
```

## See also

- [bits](bits.md): the bits of a value
- [sgcl::float16](README.md)
