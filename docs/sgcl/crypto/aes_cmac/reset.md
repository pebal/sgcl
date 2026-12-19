[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::reset

```cpp
void reset() noexcept;
```

Drops the message and keeps the key: the MAC as the constructor made it, for the next message under the same key
without setting the key up again. The bytes that waited for the last block are zeroed.

## Parameters

None.

## Return value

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
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    crypto::aes_cmac mac(key);
    mac.update("a message of yesterday");
    mac.reset();
    println(encoding::hex::encode(mac.value()));  // the empty message's tag
}
```

Output:

```text
bb1d6929e95937287fa37d129b756746
```

## See also

- [(constructor)](aes_cmac.md): a MAC under a key
- [sgcl::crypto::aes_cmac](README.md)
