[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::verify

```cpp
[[nodiscard]] bool verify(span<const byte> data, span<const byte> signature) const;
```

Whether `signature` is the key's over `data`, in COSE's form: r ‖ s of the curve's size for ESxxx (the hash of the
algorithm over the data), the 64 bytes of Ed25519, the 114 of Ed448, PKCS #1 v1.5 for RS256, PSS with a salt of 32 for PS256.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the signed bytes |
| `signature` | the signature |

## Return value

`true` when it verifies.

## Complexity

One verification.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto signer = crypto::p256::private_key::generate();
    crypto::cose::key key(signer.public_key());
    auto sig = signer.sign_digest_raw(crypto::sha256::of("data"));
    println("{} {}", key.verify(string("data").as_span(), sig),
            key.verify(string("other").as_span(), sig));
}
```

Output:

```text
true false
```

## See also

- [verify_der](verify_der.md): ECDSA in DER
- [sgcl::crypto::cose::key](README.md)
