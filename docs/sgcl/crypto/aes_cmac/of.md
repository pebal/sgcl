[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::of

```cpp
static array<byte, 16> of(span<const byte> data, span<const byte> key);
```

The tag of `data` under `key` in one call: a MAC made with the key, updated with the data, asked its value. The data
comes first and the key after it, as [hmac](../hmac/of.md)'s; the MAC made inside zeroes its key when the call returns.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the message, bytes (a text through `as_span()`) |
| `key` | the AES key, 16, 24 or 32 bytes |

## Return value

The tag, 16 bytes.

## Complexity

Linear in the length of `data`.

## Exceptions

`invalid_argument` when `key` is not 16, 24 or 32 bytes.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // SP 800-38B, example D.3 #1: AES-256 and the empty message
    vector<byte> key = encoding::hex::decode(
        "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4").value();
    println(encoding::hex::encode(crypto::aes_cmac::of(vector<byte>(), key)));
}
```

Output:

```text
028962f61b7bf89efc6b551f4667d983
```

## See also

- [(constructor)](aes_cmac.md): the key alone, for a message in pieces
- [verify](verify.md): checks a received tag
- [sgcl::crypto::aes_cmac](README.md)
