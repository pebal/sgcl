[sgcl](../../README.md) › [core](../README.md) › [bfloat16](README.md)

# sgcl::bfloat16::bits

```cpp
constexpr uint16_t bits() const noexcept;
```

The value's 16 bits: the upper 16 bits of a binary32: 1 sign bit, 8 exponent bits, 7 fraction bits. What a file or a buffer of bfloat16 values holds, in the byte order of the
machine.

## Parameters

None.

## Return value

The bits.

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
    println("{:#06x}", bfloat16(1).bits());
    println("{:#06x}", bfloat16(-2).bits());
    println("{:#06x}", bfloat16(0.1).bits());
}
```

Output:

```text
0x3f80
0xc000
0x3dcd
```

## See also

- [from_bits](from_bits.md): the value with these bits
- [sgcl::bfloat16](README.md)
