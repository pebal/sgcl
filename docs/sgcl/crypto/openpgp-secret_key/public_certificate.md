[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::public_certificate

```cpp
certificate public_certificate() const;
```

Returns the key's [certificate](../openpgp-certificate/README.md), its public part: what is published, given to
correspondents to [encrypt](../openpgp-encrypt.md) to and [verify](../openpgp-verify.md) with. It holds no secret.

## Parameters

None.

## Return value

The certificate.

## Complexity

Linear in the size of the certificate: it is copied into a certificate of its own.

## Exceptions

`logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto cert = key.public_certificate();
    println("{}", cert.to_armor().starts_with("-----BEGIN PGP PUBLIC KEY BLOCK-----"));
}
```

Output:

```text
true
```

## See also

- [certificate](../openpgp-certificate/README.md)
- [sgcl::crypto::openpgp::secret_key](README.md)
