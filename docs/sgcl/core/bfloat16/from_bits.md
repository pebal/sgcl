[sgcl](../../README.md) › [core](../README.md) › [bfloat16](README.md)

# sgcl::bfloat16::from_bits

```cpp
static constexpr bfloat16 from_bits(uint16_t bits) noexcept;
```

The value whose 16 bits are `bits`: the upper 16 bits of a binary32: 1 sign bit, 8 exponent bits, 7 fraction bits. Every pattern is a value: the patterns of an all-ones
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
    bfloat16 one = bfloat16::from_bits(0x3f80);
    bfloat16 least = bfloat16::from_bits(0x0001);   // the least subnormal: 2^-133
    println("{} {}", one, least);
    println("{}", float(least) == 0x1p-133f);
}
```

Output:

```text
1 9e-41
true
```

## See also

- [bits](bits.md): the bits of a value
- [sgcl::bfloat16](README.md)
