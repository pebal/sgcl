[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md) › [private_key](README.md)

# sgcl::crypto::pkcs11::private_key::id

```cpp
const vector<byte>& id() const noexcept;
```

The key's CKA_ID: what ties it to its public key and its certificate on the token, what
[session::store](../pkcs11-session/store.md) stores a certificate under and [session::key_by_id](../pkcs11-session/key_by_id.md)
finds it by. [session::generate](../pkcs11-session/generate.md) makes it the SHA-1 of the public key unless given.

## Parameters

None.

## Return value

The id.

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
    println("{}", key->id().size());
}
```

Output:

```text
20
```

## See also

- [label](label.md)
- [sgcl::crypto::pkcs11::private_key](README.md)
