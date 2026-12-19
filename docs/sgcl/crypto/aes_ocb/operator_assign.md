[sgcl](../../README.md) › [crypto](../README.md) › [aes_ocb](README.md)

# sgcl::crypto::aes_ocb::operator=

```cpp
aes_ocb& operator=(aes_ocb&& other) noexcept;    // (1)
aes_ocb& operator=(const aes_ocb&) = delete;     // (2)
```

1. Takes the key and the tag's length of `other` over, written over what this object held; `other` is overwritten
   with zeros and holds no key. An assignment of an object to itself does nothing.
2. The key is not copied by accident: a copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the object whose key is taken over |

## Return value

`*this`.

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
    crypto::aes_ocb ocb(vector<byte>(16));
    crypto::aes_ocb next(vector<byte>(32), 8);
    ocb = std::move(next);
    println("{} {} {}", ocb.key_size(), ocb.tag_size(), next.key_size());
}
```

Output:

```text
32 8 0
```

## See also

- [(constructor)](aes_ocb.md): sets up a key
- [clone](clone.md): a copy of the key, made on purpose
- [sgcl::crypto::aes_ocb](README.md)
