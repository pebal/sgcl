[sgcl](../../README.md) › [crypto](../README.md) › [aes_gcm_siv](README.md)

# sgcl::crypto::aes_gcm_siv::operator=

```cpp
aes_gcm_siv& operator=(aes_gcm_siv&& other) noexcept;    // (1)
aes_gcm_siv& operator=(const aes_gcm_siv&) = delete;     // (2)
```

1. Takes the key of `other` over, written over the key this object held; `other` is overwritten with zeros and
   holds no key. An assignment of an object to itself does nothing.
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
    crypto::aes_gcm_siv siv(vector<byte>(16));
    crypto::aes_gcm_siv next(vector<byte>(32));
    siv = std::move(next);
    println("{} {}", siv.key_size(), next.key_size());
}
```

Output:

```text
32 0
```

## See also

- [(constructor)](aes_gcm_siv.md): sets up a key
- [clone](clone.md): a copy of the key, made on purpose
- [sgcl::crypto::aes_gcm_siv](README.md)
