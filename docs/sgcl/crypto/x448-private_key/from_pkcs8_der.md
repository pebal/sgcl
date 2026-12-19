[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::from_pkcs8_der

```cpp
static expected<private_key, error> from_pkcs8_der(span<const byte> der) noexcept;
```

Makes the key of a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.111), the 56 bytes inside, the DER that OpenSSL
writes. The reading is strict DER. A version 1 PKCS #8 (RFC 5958's OneAsymmetricKey) may carry the public key, which
must be the one the key gives, and attributes, which are skipped. The bytes go from `der` into the object; nothing of
them is left in managed memory.

An EncryptedPrivateKeyInfo under a password is read by [mixin::private_key](../mixin/private_key/README.md)'s
[from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md).

## Parameters

| Parameter | Description |
|---|---|
| `der` | the DER of the PrivateKeyInfo |

## Return value

The key, or an [error](../error/README.md): `errc::unsupported` for another algorithm's key, `errc::malformed` for DER that
cannot be read, with the [offset](../error/offset.md) where it was found, and `errc::invalid_key` for a public key
that is not the private key's.

## Complexity

Linear in the size of `der`, and one fixed-base multiplication.

## Exceptions

None.

## Notes

The DER holds the key: a program keeps it in a [secret_bytes](../secret_bytes/README.md), as
[to_pkcs8_der](to_pkcs8_der.md) gives it, and reads a file of it with [read_secret](../read_secret.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §6.2's private key of Alice in a PKCS #8
    vector<byte> der = encoding::hex::decode(
        "3046020100300506032b656f043a0438"
        "9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28d"
        "d9c9baf574a9419744897391006382a6f127ab1d9ac2d8c0a598726b");
    auto key = crypto::x448::private_key::from_pkcs8_der(der);
    println("{}", encoding::hex::encode(key->public_key().bytes()));

    // the same DER under Ed448's OID, 1.3.101.113
    der[11] = byte{0x71};
    println("{}", crypto::x448::private_key::from_pkcs8_der(der).error().message());
}
```

Output:

```text
9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c22c5d9bbc836647241d953d40c5b12da88120d53177f80e532c41fa0
offset 9: the key is of another algorithm
```

## See also

- [to_pkcs8_der](to_pkcs8_der.md): the reverse
- [from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md): the key of an EncryptedPrivateKeyInfo under a password
- [from_pem](../mixin/private_key/from_pem.md): the key of PEM text
- [sgcl::crypto::x448::private_key](README.md)
