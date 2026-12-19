[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::kind

```cpp
x509::key_kind kind() const noexcept;
```

The key's kind: RSA, P-256, P-384, P-521 or Ed25519 ([x509::key_kind](../x509-key_kind.md)).

## Parameters

None.

## Return value

The kind.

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
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::ed25519, {.label = "signer"});
    println("{}", key->kind() == crypto::x509::key_kind::ed25519);
}
```

Output:

```text
true
```

## See also

- [public_key](public_key.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
