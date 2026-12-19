[sgcl](../../README.md) › [crypto](../README.md) › [cose](../cose.md) › [key](README.md)

# sgcl::crypto::cose::key::verify_der

```cpp
[[nodiscard]] bool verify_der(span<const byte> data, span<const byte> signature) const;
```

Whether `signature` is the key's over `data`, an ECDSA signature in DER (what WebAuthn's authenticators give); for a
key that is not ECDSA, what [verify](verify.md) says.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the signed bytes |
| `signature` | the signature, DER for ECDSA |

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
    auto der = signer.sign_digest(crypto::sha256::of("data"));
    println("{}", key.verify_der(string("data").as_span(), der));
}
```

Output:

```text
true
```

## See also

- [verify](verify.md): COSE's form
- [sgcl::crypto::cose::key](README.md)
