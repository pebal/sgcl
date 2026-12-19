[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::certificate

```cpp
expected<x509::certificate, error> certificate(string_view label) const;
```

The certificate of the label (CKO_CERTIFICATE), read from its CKA_VALUE.

## Parameters

| Parameter | Description |
|---|---|
| `label` | CKA_LABEL |

## Return value

The certificate, or a [crypto::error](../error/README.md): `errc::not_found` for none, the parse's error for a value
that is not one.

## Complexity

Linear in the number of the token's objects and the certificate's size.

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
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "web"});
    session->store(crypto::x509::create_certificate({.common_name = "web"}, *key).value(), "web",
                   key->id());
    println("{}", session->certificate("web")->subject().common_name());
}
```

Output:

```text
web
```

## See also

- [certificates](certificates.md), [store](store.md)
- [sgcl::crypto::pkcs11::session](README.md)
