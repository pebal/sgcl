[sgcl](../../README.md) › [crypto](../README.md) › [aes_siv](README.md)

# sgcl::crypto::aes_siv::from_key

```cpp
static expected<aes_siv, error> from_key(span<const byte> key) noexcept;
```

Sets up a key that came with data, a file or a message, whose length the program cannot vouch for: a key of the
wrong length is an error, where the [constructor](aes_siv.md) throws.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key's bytes: 32, 48 or 64 of them make a key |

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
    auto broken = crypto::aes_siv::from_key(vector<byte>(16));
    println("{}", broken.error().message());
    auto siv = crypto::aes_siv::from_key(vector<byte>(48));
    println("{}", siv->key_size());
}
```

Output:

```text
sgcl::crypto::aes_siv: a key of 16 bytes, not 32, 48 or 64
48
```

## See also

- [(constructor)](aes_siv.md): a key whose length the program fixes
- [error](../error/README.md): the error of the module
- [sgcl::crypto::aes_siv](README.md)
