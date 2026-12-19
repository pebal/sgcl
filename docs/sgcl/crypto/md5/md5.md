[sgcl](../../README.md) › [crypto](../README.md) › [md5](README.md)

# sgcl::crypto::md5::md5

```cpp
md5() noexcept;
```

Makes a hasher that has hashed nothing: the four chaining words at the initial values of RFC 1321 §3.3, an empty block
and a length of zero. Its `value()` is the digest of the empty message. Copying a hasher is the other way to make
one: the copy goes on from where the original stood.

## Parameters

None.

## Complexity

Constant.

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
    println(encoding::hex::encode(h.value()));
}
```

Output:

```text
d41d8cd98f00b204e9800998ecf8427e
```

## See also

- [update](update.md): hashes bytes in
- [reset](reset.md): back to what the constructor made
- [sgcl::crypto::md5](README.md)
