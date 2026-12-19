[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::value

```cpp
array<byte, 16> value() const noexcept;
```

The tag of the message so far. The last block, padded when it is short and XORed with its subkey, is encrypted on a
copy of the chain, so the MAC goes on: more `update` after `value()` gives the tag of the longer message. On an object
moved from it is the tag of nothing under no key, of no use.

## Parameters

None.

## Return value

The tag, 16 bytes.

## Complexity

Constant: one block encrypted.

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
    crypto::aes_cmac mac(key);
    println(encoding::hex::encode(mac.value()));
    mac.update(encoding::hex::decode("6bc1bee22e409f96e93d7e117393172a").value());
    println(encoding::hex::encode(mac.value()));
}
```

Output:

```text
bb1d6929e95937287fa37d129b756746
070a16b46b4d4144f79bdd9dd04a287c
```

## See also

- [verify](verify.md): checks a received tag
- [digest](digest.md): the same bytes
- [sgcl::crypto::aes_cmac](README.md)
