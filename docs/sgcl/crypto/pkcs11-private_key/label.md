[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::label

```cpp
const string& label() const noexcept;
```

The key's label (CKA_LABEL), as the token holds it.

## Parameters

None.

## Return value

The label.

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
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "signer"});
    println("{}", key->label());
}
```

Output:

```text
signer
```

## See also

- [id](id.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
