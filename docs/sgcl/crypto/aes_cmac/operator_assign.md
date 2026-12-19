[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::operator=

```cpp
aes_cmac& operator=(aes_cmac&& other) noexcept;    // (1)
aes_cmac& operator=(const aes_cmac&) = delete;     // (2)
```

1. Takes the key and the message so far of `other` over, written over what this object held; `other` is overwritten
   with zeros and holds no key. An assignment of an object to itself does nothing.
2. The key is not copied by accident: a copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the MAC whose key and message are taken over |

## Return value

`*this`.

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
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    crypto::aes_cmac mac(vector<byte>(16));
    crypto::aes_cmac next(key);
    mac = std::move(next);
    println("{} {}", encoding::hex::encode(mac.value()), next.key_size());
}
```

Output:

```text
bb1d6929e95937287fa37d129b756746 0
```

## See also

- [(constructor)](aes_cmac.md): a MAC under a key
- [clone](clone.md): a copy, made on purpose
- [sgcl::crypto::aes_cmac](README.md)
