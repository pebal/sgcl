[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::operator=

```cpp
aes_xts& operator=(aes_xts&& other) noexcept;    // (1)
aes_xts& operator=(const aes_xts&) = delete;     // (2)
```

1. Takes the keys of `other` over, written over the keys this object held; `other` is overwritten with zeros and
   holds no key. An assignment of an object to itself does nothing.
2. The keys are not copied by accident: a copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the object whose keys are taken over |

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
    crypto::aes_xts xts(crypto::random::bytes(32));
    crypto::aes_xts next(crypto::random::bytes(64));
    xts = std::move(next);
    println("{} {}", xts.key_size(), next.key_size());
}
```

Output:

```text
64 0
```

## See also

- [(constructor)](aes_xts.md): sets up the keys
- [clone](clone.md): a copy of the keys, made on purpose
- [sgcl::crypto::aes_xts](README.md)
