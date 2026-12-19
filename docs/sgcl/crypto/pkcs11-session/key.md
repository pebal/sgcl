[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [session](README.md)

# sgcl::crypto::pkcs11::session::key

```cpp
expected<pkcs11::private_key, error> key(string_view label) const;
```

The private key of the label, with its kind and its public half: from the token's public key object of the same
CKA_ID, else from its certificate of that id, else from the private key's own attributes (an RSA key's modulus).

## Parameters

| Parameter | Description |
|---|---|
| `label` | CKA_LABEL |

## Return value

The key, or a [crypto::error](../error/README.md): `errc::not_found` for none, `errc::invalid_key` for two of the
label, or a key whose public half is nowhere on the token; `errc::unsupported` for a key of a kind the module does not
have.

## Complexity

Linear in the number of the token's objects.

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
    session->generate(crypto::x509::key_kind::ed25519, {.label = "ed"});
    auto key = session->key("ed");
    println("{}", key->kind() == crypto::x509::key_kind::ed25519);
    println("{}", session->key("none").error().message());
}
```

Output:

```text
true
sgcl::crypto::pkcs11: no private key of the label none
```

## See also

- [key_by_id](key_by_id.md)
- [sgcl::crypto::pkcs11::session](README.md)
