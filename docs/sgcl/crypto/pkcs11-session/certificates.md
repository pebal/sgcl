[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::certificates

```cpp
expected<x509::chain, error> certificates() const;
```

Every certificate of the token that parses, in the order the token lists them.

## Parameters

None.

## Return value

The certificates, or a [crypto::error](../error/README.md): `errc::unavailable` for a token gone.

## Complexity

Linear in the number of the token's objects and the certificates' sizes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "a"});
    session->store(crypto::x509::create_certificate({.common_name = "a"}, *key).value(), "a",
                   key->id());
    println("{}", session->certificates()->size());
}
```

Output:

```text
1
```

## See also

- [certificate](certificate.md)
- [sgcl::crypto::pkcs11::session](README.md)
