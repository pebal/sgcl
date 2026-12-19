[sgcl](../../README.md) › [hash](../README.md) › [crc](README.md)

# sgcl::hash::crc::digest

```cpp
array<byte, 8> digest() const noexcept;
```

`value()` as eight bytes, the most significant first: the form a function written over any hasher
([family::hasher](../family/hasher.md)) takes. A CRC of w bits is its last (w + 7) / 8 bytes, the ones before them 0. A
protocol that sends a CRC in its own order (Modbus sends its low byte first) writes `value()` itself.

## Parameters

None.

## Return value

The value as an `array<byte, 8>`, big-endian.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::crc h(hash::crc_model::crc16_xmodem);
    h.update("123456789");
    println("{}", encoding::hex::encode(h.digest()));
}
```

Output:

```text
00000000000031c3
```

## See also

- [value](value.md): the CRC as a number
- [sgcl::hash::crc](README.md)
