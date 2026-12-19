[sgcl](../../README.md) › [hash](../README.md) › [murmur3_32](README.md)

# sgcl::hash::murmur3_32::digest

```cpp
array<byte, 4> digest() const noexcept;
```

`value()` as four bytes, the most significant first, as every digest of the module: the form a function written
over any hasher ([family::hasher](../family/hasher.md)) takes.

## Parameters

None.

## Return value

The hash as an `array<byte, 4>`, big-endian.

## Complexity

Constant: as [value](value.md).

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::murmur3_32 h;
    h.update("hello");
    println("{:08x}", h.value());
    println("{}", encoding::hex::encode(h.digest()));
}
```

Output:

```text
248bfa47
248bfa47
```

## See also

- [value](value.md): the hash as a number
- [sgcl::hash::murmur3_32](README.md)
