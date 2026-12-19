[sgcl](../../README.md) › [crypto](../README.md) › [md5](README.md)

# sgcl::crypto::md5::value

```cpp
array<byte, 16> value() const noexcept;
```

The digest of everything hashed in so far. The padding and the last blocks are computed on a copy of the state, so the
hasher goes on: more `update` after `value()` gives the digest of the longer message, as Go's `Sum` leaves its hash
as it was.

## Parameters

None.

## Return value

The digest, 16 bytes.

## Complexity

Constant: one or two compressions of the last block.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::md5 h;
    h.update("a");
    println(encoding::hex::encode(h.value()));
    h.update("bc");
    println(encoding::hex::encode(h.value()));
}
```

Output:

```text
0cc175b9c0f1b6a831c399e269772661
900150983cd24fb0d6963f7d28e17f72
```

## See also

- [digest](digest.md): the same bytes, under the name every hasher has
- [update](update.md): hashes bytes in
- [sgcl::crypto::md5](README.md)
