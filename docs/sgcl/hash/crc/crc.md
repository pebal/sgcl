[sgcl](../../README.md) › [hash](../README.md) › [crc](README.md)

# sgcl::hash::crc::crc

```cpp
explicit crc(const crc_model& m);
```

Makes a hasher of the [model](../crc_model.md) `m`, of no bytes yet. A named model of the catalogue takes the table
the compiler made for it (or, a reflected one of 32 or 64 bits, the engine of crc32 and crc64); any other model gets a
table of 16 entries made here, sixteen short loops. Nothing is allocated.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the model: a named one (`crc_model::crc16_modbus`) or six parameters of one's own |

## Complexity

Constant.

## Exceptions

- `invalid_argument` when the width is 0 or past 64, the polynomial, the start or the final XOR has bits past the
  width, or the polynomial is even.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    hash::crc h(hash::crc_model::crc8_autosar);
    h.update("123456789");
    println("{:02x}", h.value());
    try {
        hash::crc bad(hash::crc_model{.width = 70});
    } catch (const std::invalid_argument&) {
        println("no such model");
    }
}
```

Output:

```text
df
no such model
```

## See also

- [crc_model](../crc_model.md)
- [sgcl::hash::crc](README.md)
