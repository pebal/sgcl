[sgcl](../../README.md) › [hash](../README.md) › [fnv32a](README.md)

# sgcl::hash::fnv32a::digest

```cpp
array<byte, 4> digest() const noexcept;
```

`value()` as four bytes, the most significant first: Go's `h.Sum(nil)`, and the form a function written over any
hasher ([family::hasher](../family/hasher.md)) takes, [crypto::sha256](../../crypto/sha256/README.md) among them.

## Parameters

None.

## Return value

The hash as an `array<byte, 4>`, big-endian.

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
    hash::fnv32a h;
    h.update("foobar");
    println("{:08x}", h.value());
    println("{}", encoding::hex::encode(h.digest()));
}
```

Output:

```text
bf9cf968
bf9cf968
```

## See also

- [value](value.md): the hash as a number
- [sgcl::hash::fnv32a](README.md)
