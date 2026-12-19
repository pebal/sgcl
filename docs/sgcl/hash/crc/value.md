[sgcl](../../README.md) › [hash](../README.md) › [crc](README.md)

# sgcl::hash::crc::value

```cpp
uint64_t value() const noexcept;
```

The CRC of the bytes hashed so far, in the low `width` bits of the result: the register taken out as the model says
(reflected or not) and XORed with its final value. It ends nothing: [update](update.md) may go on after it.

## Parameters

None.

## Return value

The CRC, a `uint64_t` whose bits past the width are 0.

## Complexity

Constant (a reflection of at most 64 bits).

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::crc h(hash::crc_model::crc5_usb);
    h.update("123456789");
    println("{:02x}", h.value());
    hash::crc g(hash::crc_model::crc64_ecma_182);
    g.update("123456789");
    println("{:016x}", g.value());
}
```

Output:

```text
19
6c40df5f0b497347
```

## See also

- [digest](digest.md): the same as bytes
- [sgcl::hash::crc](README.md)
