[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::bytes

```cpp
secret<56> bytes() const;
```

Returns the 56 secret bytes of the key, as they were given or generated, not clamped: what
[from_bytes](from_bytes.md) takes back. They come as a [secret\<56\>](../secret/README.md), move-only and zeroed when it
goes.

## Parameters

None.

## Return value

The bytes of the key.

## Complexity

Constant.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x448::private_key::generate();
    crypto::secret<56> saved = key.bytes();

    auto restored = crypto::x448::private_key::from_bytes(saved);
    println("{} {}", saved.size, restored == key);
}
```

Output:

```text
56 true
```

## See also

- [from_bytes](from_bytes.md): the reverse
- [to_pkcs8_der](to_pkcs8_der.md): the key in a PKCS #8
- [sgcl::crypto::x448::private_key](README.md)
