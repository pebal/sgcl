[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::digest

```cpp
array<byte, 16> digest() const noexcept;
```

The tag of the message so far, the same bytes as [value](value.md): every hasher has both, `value()` the result in
its natural type and `digest()` as bytes, so that code over any hasher ([hash::family::hasher](../../hash/family/hasher.md)) reads it one way.

## Parameters

None.

## Return value

The tag, 16 bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_cmac mac(vector<byte>(16));
    mac.update("abc");
    println("{} {}", mac.digest() == mac.value(), mac.digest().size());
}
```

Output:

```text
true 16
```

## See also

- [value](value.md): the same bytes
- [sgcl::crypto::aes_cmac](README.md)
