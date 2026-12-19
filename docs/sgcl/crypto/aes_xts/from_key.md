[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::from_key

```cpp
static expected<aes_xts, error> from_key(span<const byte> key) noexcept;
```

Sets up a key that came with data, a key file or a volume's header, whose length and halves the program cannot
vouch for: a key of the wrong length, or of two equal halves, is an error, where the [constructor](aes_xts.md)
throws.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key's bytes: 32, 48 or 64 of them, two different halves |

## Return value

The object, or an [error](../error/README.md) of [errc::invalid_key](../errc.md) whose message says why.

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
    println("{}", crypto::aes_xts::from_key(vector<byte>(40)).error().message());
    println("{}", crypto::aes_xts::from_key(vector<byte>(64)).error().message());
    auto xts = crypto::aes_xts::from_key(crypto::random::bytes(64));
    println("{}", xts->key_size());
}
```

Output:

```text
sgcl::crypto::aes_xts: a key of 40 bytes, not 32, 48 or 64
aes_xts: the data key and the tweak key are the same
64
```

## See also

- [(constructor)](aes_xts.md): a key the program vouches for
- [error](../error/README.md): the error of the module
- [sgcl::crypto::aes_xts](README.md)
