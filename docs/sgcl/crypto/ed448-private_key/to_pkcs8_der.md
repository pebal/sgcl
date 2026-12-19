[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::to_pkcs8_der

```cpp
secret_bytes to_pkcs8_der() const;
```

Returns the key as a PKCS #8 PrivateKeyInfo (RFC 8410, OID 1.3.101.113), the seed inside, 73 bytes, version 0, byte
for byte as OpenSSL writes it. It holds the seed, so it comes as a [secret_bytes](../secret_bytes/README.md), never in
managed memory.

The key sealed under a password, an EncryptedPrivateKeyInfo, is [mixin::private_key](../mixin/private_key/README.md)'s
[to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md).

## Parameters

None.

## Return value

The DER, 73 bytes.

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
    // RFC 8032 §7.4's "Blank" seed: the DER is a fixed header and the seed
    auto seed = encoding::hex::decode(
        "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6"
        "e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b");
    auto key = crypto::ed448::private_key::from_seed(seed);
    crypto::secret_bytes der = key->to_pkcs8_der();

    auto header = encoding::hex::decode("3047020100300506032b6571043b0439");
    println("{}", der.size());
    println("{}", crypto::constant_time::equal(der.as_span().first(16), header));
    println("{}", crypto::constant_time::equal(der.as_span().subspan(16), seed));
}
```

Output:

```text
73
true
true
```

## See also

- [from_pkcs8_der](from_pkcs8_der.md): the reverse
- [to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md): the key sealed under a password
- [to_pem](../mixin/private_key/to_pem.md): the same in PEM
- [sgcl::crypto::ed448::private_key](README.md)
