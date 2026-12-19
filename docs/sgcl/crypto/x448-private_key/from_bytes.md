[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::from_bytes

```cpp
static expected<private_key, error> from_bytes(span<const byte> bytes) noexcept;
```

Makes the key of 56 bytes, and computes its public key. Any 56 bytes are a key: they are clamped (the two low bits
cleared, the top bit set) each time they are used, not here, so [bytes](bytes.md) gives back what was given; two
keys whose bytes differ only in the bits clamping sets have the same public key and the same secrets, and are not
equal by [==](operator_cmp.md).

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the 56 bytes of the key |

## Return value

The key, or an [error](../error/README.md) `errc::invalid_key` when `bytes` is not 56 bytes long.

## Complexity

Constant: one fixed-base multiplication and one inversion.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §6.2's private key of Alice, and the same with the two low bits flipped
    vector<byte> bytes = encoding::hex::decode(
        "9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28d"
        "d9c9baf574a9419744897391006382a6f127ab1d9ac2d8c0a598726b");
    auto alice = crypto::x448::private_key::from_bytes(bytes);
    println("{}", encoding::hex::encode(alice->public_key().bytes()));

    bytes[0] ^= byte{3};
    auto flipped = crypto::x448::private_key::from_bytes(bytes);
    println("{} {}", flipped->public_key() == alice->public_key(), flipped == alice);

    auto short_key = crypto::x448::private_key::from_bytes(bytes.as_slice().subslice(1));
    println("{}", short_key.error().message());
}
```

Output:

```text
9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c22c5d9bbc836647241d953d40c5b12da88120d53177f80e532c41fa0
true false
an X448 private key is 56 bytes
```

## See also

- [generate](generate.md): a new key
- [bytes](bytes.md): the reverse
- [sgcl::crypto::x448::private_key](README.md)
