[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::float16::bits

```cpp
constexpr uint16_t bits() const noexcept;
```

The value's 16 bits: 1 sign bit, 5 exponent bits, 10 fraction bits. What a file or a buffer of float16 values holds, in the byte order of the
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
    println("{:#06x}", float16(1).bits());
    println("{:#06x}", float16(-2).bits());
    println("{:#06x}", float16(0.1).bits());
    println("{:#06x}", (-float16(0)).bits());   // -0: the sign bit alone
}
```

Output:

```text
0x3c00
0xc000
0x2e66
0x8000
```

## See also

- [from_bits](from_bits.md): the value with these bits
- [sgcl::float16](README.md)
