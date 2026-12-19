[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::from_key

```cpp
static expected<aes_cmac, error> from_key(span<const byte> key) noexcept;
```

Sets up a key that came with data, a file or a message, whose length the program cannot vouch for: a key of the
wrong length is an error, where the [constructor](aes_cmac.md) throws.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key's bytes: 16, 24 or 32 of them make a key |

## Return value

The MAC, or an [error](../error/README.md) of [errc::invalid_key](../errc.md) whose message names the length.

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
    vector<byte> stored = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f").value();
    auto broken = crypto::aes_cmac::from_key(stored);
    println("{}", broken.error().message());
    stored.push_back(byte(0x3c));
    auto mac = crypto::aes_cmac::from_key(stored);
    println("{}", mac->key_size());
}
```

Output:

```text
aes_cmac: a key of 15 bytes
16
```

## See also

- [(constructor)](aes_cmac.md): a key whose length the program fixes
- [error](../error/README.md): the error of the module
- [sgcl::crypto::aes_cmac](README.md)
