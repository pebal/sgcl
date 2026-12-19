[sgcl](../../README.md) › [hash](../README.md) › [crc](README.md)

# sgcl::hash::crc::update

```cpp
void update(span<const byte> data) noexcept;
```

Hashes `data` after the bytes hashed before, so that a CRC in pieces is the CRC in one call. A text, the digest of
another hasher and a span of bytes the caller may write go in through the overloads of
[mixin::hasher::update](../mixin/hasher/update.md). It never fails.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to hash |

## Return value

None.

## Complexity

Linear in `data.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::crc h(hash::crc_model::crc16_ibm_3740);
    h.update("1234");
    h.update("56789");
    println("{:04x}", h.value());
}
```

Output:

```text
29b1
```

## See also

- [of](../mixin/hasher/of.md): the same in one call
- [sgcl::hash::crc](README.md)
