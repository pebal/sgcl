[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::private_key_pem

```cpp
crypto::secret_text private_key_pem() const;
```

The private key as PEM, `PRIVATE KEY` over its PKCS #8, as OpenSSL writes it: what a signer made by
[generate](generate.md) is kept as, and read back by the [constructor](signer.md) or a
[fields](../signer-fields.md)' `key_pem`, which takes it as it is. A [secret_text](../../../crypto/secret_text/README.md),
the form of a secret that is text: never managed memory, zeroed when it goes; its bytes through `as_span()`.

## Parameters

None.

## Return value

The PEM text.

## Complexity

Linear in the key.

## Exceptions

`std::logic_error` for a signer whose key is on a PKCS #11 token ([from_key](from_key.md)): a token's key is not
exported; for an empty handle (default-constructed); and after [close](close.md).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto s = net::dkim::signer::generate({.domain = "example.com", .selector = "s1"},
                                         net::dkim::algorithm::ed25519_sha256);
    crypto::secret_text pem = s.private_key_pem();
    println("{} bytes", pem.size());
    net::dkim::signer again({.domain = "example.com", .selector = "s1", .key_pem = pem.clone()});
    println("{}", again.record() == s.record());
}
```

Output:

```text
119 bytes
true
```

## See also

- [generate](generate.md), [(constructor)](signer.md), [from_key](from_key.md)
- [signer](README.md)
