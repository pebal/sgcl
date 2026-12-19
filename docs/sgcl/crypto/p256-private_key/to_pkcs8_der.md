[sgcl](../../README.md) › [crypto](../README.md) › [p256](../p256.md) › [private_key](README.md)

# sgcl::crypto::p256::private_key::to_pkcs8_der

```cpp
secret_bytes to_pkcs8_der() const;
```

The key as a PKCS #8 PrivateKeyInfo (RFC 5208): `id-ecPublicKey` with the named curve, and inside it the SEC 1
ECPrivateKey with the scalar and the public key, byte for byte as Go's `x509.MarshalPKCS8PrivateKey` and OpenSSL
write it. It is the DER of a `PRIVATE KEY` block in PEM ([to_pem](../mixin/private_key/to_pem.md)), and what
[from_pkcs8_der](from_pkcs8_der.md) reads: 138 bytes on P-256, 185 on P-384.

The key sealed under a password, an EncryptedPrivateKeyInfo, is [mixin::private_key](../mixin/private_key/README.md)'s
[to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md).

## Parameters

None.

## Return value

The DER, in a [secret_bytes](../secret_bytes/README.md): it holds the secret scalar, so it is zeroed when it goes
and never lies in managed memory.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    auto stored = key.to_pkcs8_der();
    println("{} bytes", stored.size());

    auto read = crypto::p256::private_key::from_pkcs8_der(stored);
    println("{}", read->public_key() == key.public_key());
}
```

Output:

```text
138 bytes
true
```

## See also

- [from_pkcs8_der](from_pkcs8_der.md): the key of its PrivateKeyInfo
- [to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md): the key sealed under a password
- [to_pem](../mixin/private_key/to_pem.md): the same DER as PEM
- [to_sec1_der](to_sec1_der.md): the older form
- [pkcs8::encrypt](../pkcs8-encrypt.md): any PrivateKeyInfo sealed
- [sgcl::crypto::p256::private_key](README.md)
