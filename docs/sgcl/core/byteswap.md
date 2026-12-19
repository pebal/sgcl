[sgcl](../README.md) › [core](README.md)

# sgcl::byteswap

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<std::integral T>
    constexpr T byteswap(T value) noexcept;
}
```

The bytes of an integer in the reverse order: `0x01020304` becomes `0x04030201`. One byte is returned as it is;
signed integers are swapped as their bits are. The standard's `std::byteswap` (C++23) when the standard library has
it, the library's own otherwise.

## How it works

On clang and GCC the swap of 2, 4 and 8 bytes is the compiler's builtin, one instruction (`rev` on ARM, `bswap` on
x86), also in constant evaluation; a 128-bit integer is its two halves swapped; elsewhere the bytes are shifted into
place, which compilers turn into the same instruction.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the integer; a type without padding bits |

## Return value

The integer with its bytes reversed.

## Complexity

Constant.

## Exceptions

None.

## Notes

To read a number of a given byte order from bytes, the decoders of [encoding](../encoding/README.md) are the
direct way; `byteswap` is the step for a value in hand.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{:#x}", byteswap(uint32_t(0x01020304)));
    println("{:#x}", byteswap(uint16_t(0xabcd)));
    static_assert(byteswap(uint64_t(1)) == 0x0100000000000000);
}
```

Output:

```text
0x4030201
0xcdab
```

## See also

- [to_underlying](to_underlying.md), [unreachable](unreachable.md): the other functions of `utility.h`
- [sgcl::core](README.md)
