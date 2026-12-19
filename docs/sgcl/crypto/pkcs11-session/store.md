[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::store

```cpp
expected<void, error> store(const x509::certificate& c, string_view label,
                            span<const byte> id) const;
```

The certificate stored on the token (C_CreateObject): an X.509 certificate object of its subject, issuer, serial
number and value, of the label and the CKA_ID — its key's id, which ties them.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the certificate |
| `label` | CKA_LABEL |
| `id` | CKA_ID: the key's ([private_key::id](../pkcs11-private_key/id.md)) |

## Return value

Nothing, or a [crypto::error](../error/README.md): `errc::unavailable` for a session that is not read-write or a
token that refuses.

## Complexity

Linear in the certificate's size.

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
    auto key = session->generate(crypto::x509::key_kind::ed25519, {.label = "me"});
    auto cert = crypto::x509::create_certificate({.common_name = "me"}, *key).value();
    println("{}", session->store(cert, "me", key->id()).has_value());
}
```

Output:

```text
true
```

## See also

- [certificate](certificate.md)
- [sgcl::crypto::pkcs11::session](README.md)
