[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [public_key](README.md)

# sgcl::crypto::x448::public_key::from_bytes

```cpp
static expected<public_key, error> from_bytes(span<const byte> bytes) noexcept;
```

Makes the key of 56 bytes, as the peer sent them. Any 56 bytes are a key, as RFC 7748 §5 has it: a value of p =
2⁴⁴⁸ − 2²²⁴ − 1 or more is reduced when the key is used. A key of small order is taken here, and refused by
[shared_secret](../x448-private_key/shared_secret.md), whose result it would make zero.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the 56 bytes of the key |

## Return value

The key, or an [error](../error/README.md) `errc::invalid_key` when `bytes` is not 56 bytes long.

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
    // RFC 7748 §6.2: Alice's public key
    auto alice = crypto::x448::public_key::from_bytes(encoding::hex::decode(
        "9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c"
        "22c5d9bbc836647241d953d40c5b12da88120d53177f80e532c41fa0"));
    println("{}", alice.has_value());

    // the all-zero key, of small order: taken here, refused by shared_secret
    auto zero = crypto::x448::public_key::from_bytes(array<byte, 56>{});
    println("{}", zero.has_value());

    auto short_key = crypto::x448::public_key::from_bytes(encoding::hex::decode("9b08f7cc"));
    println("{}", short_key.error().message());
}
```

Output:

```text
true
true
an X448 public key is 56 bytes
```

## See also

- [from_pkix_der](from_pkix_der.md): the key of a SubjectPublicKeyInfo
- [bytes](bytes.md): the reverse
- [sgcl::crypto::x448::public_key](README.md)
