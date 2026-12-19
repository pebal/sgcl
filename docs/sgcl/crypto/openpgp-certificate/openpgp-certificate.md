[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::certificate

```cpp
certificate() = delete;                            // (1)
certificate(const certificate& other) noexcept;    // (2), implicitly declared
```

1. There is no empty certificate: one is read by [parse](parse.md) or [parse_all](parse_all.md), or taken from a
   secret key's [public_certificate](../openpgp-secret_key/public_certificate.md).
2. A copy of the handle: the two share the certificate, which is immutable.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the certificate shared |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    crypto::openpgp::certificate cert = key.public_certificate();
    crypto::openpgp::certificate copy = cert;
    println("{}", copy == cert);
}
```

Output:

```text
true
```

## See also

- [parse](parse.md): a certificate read
- [sgcl::crypto::openpgp::certificate](README.md)
