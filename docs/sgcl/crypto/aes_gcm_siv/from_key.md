[sgcl](../../README.md) › [crypto](../README.md) › [aes_gcm_siv](README.md)

# sgcl::crypto::aes_gcm_siv::from_key

```cpp
static expected<aes_gcm_siv, error> from_key(span<const byte> key) noexcept;
```

Sets up a key that came with data, a file or a message, whose length the program cannot vouch for: a key of the
wrong length, AES-192's 24 bytes among them, is an error, where the [constructor](aes_gcm_siv.md) throws.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key's bytes: 16 or 32 of them make a key |

## Return value

The object, or an [error](../error/README.md) of [errc::invalid_key](../errc.md) whose message names the length.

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
    auto broken = crypto::aes_gcm_siv::from_key(vector<byte>(24));
    println("{}", broken.error().message());
    auto siv = crypto::aes_gcm_siv::from_key(vector<byte>(32));
    println("{}", siv->key_size());
}
```

Output:

```text
sgcl::crypto::aes_gcm_siv: a key of 24 bytes, not 16 or 32
32
```

## See also

- [(constructor)](aes_gcm_siv.md): a key whose length the program fixes
- [error](../error/README.md): the error of the module
- [sgcl::crypto::aes_gcm_siv](README.md)
