[sgcl](../../README.md) › [hash](../README.md) › [murmur3_128](README.md)

# sgcl::hash::murmur3_128::digest

```cpp
array<byte, 16> digest() const noexcept;
```

The reference's 16 bytes of output: h1, then h2, each little-endian — what Guava's `asBytes` and Python's
`mmh3.hash_bytes` give, and what SMHasher's verification hashes. Unlike every other digest of the module it is not
the value big-endian: MurmurHash3's 128 bits have no such form anywhere.

## Parameters

None.

## Return value

The hash as an `array<byte, 16>`.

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
    hash::murmur3_128 h;
    h.update("hello");
    auto [h1, h2] = h.value();
    println("{:016x} {:016x}", h1, h2);
    println("{}", encoding::hex::encode(h.digest()));
}
```

Output:

```text
cbd8a7b341bd9b02 5b1e906a48ae1d19
029bbd41b3a7d8cb191dae486a901e5b
```

## See also

- [value](value.md): the hash as its two halves
- [sgcl::hash::murmur3_128](README.md)
