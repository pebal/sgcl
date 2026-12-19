[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::public_key

```cpp
const x509::public_key& public_key() const noexcept;
```

The key's public half ([x509::public_key](../x509-public_key/README.md)), read when the key was found:
from the token's public key object of the same CKA_ID, else from its certificate of that id, else from the private
key's own attributes. What verifies its signatures and encrypts to it.

## Parameters

None.

## Return value

The public key.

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
    auto key = session->generate(crypto::x509::key_kind::rsa, {.label = "signer"});
    string m = "data";
    auto sig = key->sign(crypto::hash_id::sha256, m.as_span());
    println("{}", key->public_key().rsa().verify(crypto::hash_id::sha256, m.as_span(), *sig));
}
```

Output:

```text
true
```

## See also

- [kind](kind.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
