[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::to_pkcs8_der

```cpp
secret_bytes to_pkcs8_der() const;
```

Returns the key as a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.111), the 56 bytes inside, 72 bytes, version 0,
byte for byte as OpenSSL writes it. It holds the key, so it comes as a [secret_bytes](../secret_bytes/README.md),
never in managed memory.

The key sealed under a password, an EncryptedPrivateKeyInfo, is [mixin::private_key](../mixin/private_key/README.md)'s
[to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md).

## Parameters

None.

## Return value

The DER, 72 bytes.

## Complexity

Constant.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7748 §6.2's private key of Alice: the DER is a fixed header and the key
    auto bytes = encoding::hex::decode(
        "9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28d"
        "d9c9baf574a9419744897391006382a6f127ab1d9ac2d8c0a598726b");
    auto key = crypto::x448::private_key::from_bytes(bytes);
    crypto::secret_bytes der = key->to_pkcs8_der();

    auto header = encoding::hex::decode("3046020100300506032b656f043a0438");
    println("{}", der.size());
    println("{}", crypto::constant_time::equal(der.as_span().first(16), header));
    println("{}", crypto::constant_time::equal(der.as_span().subspan(16), bytes));
}
```

Output:

```text
72
true
true
```

## See also

- [from_pkcs8_der](from_pkcs8_der.md): the reverse
- [to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md): the key sealed under a password
- [to_pem](../mixin/private_key/to_pem.md): the same in PEM
- [sgcl::crypto::x448::private_key](README.md)
