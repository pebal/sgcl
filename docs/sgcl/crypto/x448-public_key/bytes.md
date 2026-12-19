[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [public_key](README.md)

# sgcl::crypto::x448::public_key::bytes

```cpp
const array<byte, 56>& bytes() const noexcept;
```

Returns the 56 bytes of the key as they were given or computed: the u coordinate little-endian, as RFC 7748 §5
writes it. They are what [from_bytes](from_bytes.md) takes back and what a peer is sent.

## Parameters

None.

## Return value

A reference to the key's bytes, valid while the key lives.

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
    // RFC 7748 §6.2's private key of Alice and the public key it gives
    auto alice = crypto::x448::private_key::from_bytes(encoding::hex::decode(
        "9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28d"
        "d9c9baf574a9419744897391006382a6f127ab1d9ac2d8c0a598726b"));
    println("{}", encoding::hex::encode(alice->public_key().bytes()));
}
```

Output:

```text
9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c22c5d9bbc836647241d953d40c5b12da88120d53177f80e532c41fa0
```

## See also

- [from_bytes](from_bytes.md): the reverse
- [to_pkix_der](to_pkix_der.md): the key in a SubjectPublicKeyInfo
- [sgcl::crypto::x448::public_key](README.md)
