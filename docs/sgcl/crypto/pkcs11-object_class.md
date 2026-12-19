[sgcl](../README.md) › [crypto](README.md) › [pkcs11](pkcs11.md)

# sgcl::crypto::pkcs11::object_class

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    enum class object_class : uint8_t { data, certificate, public_key, private_key, secret_key };
}
```

`sgcl::crypto::pkcs11::object_class` is the class of an object on a token (CKA_CLASS), its values those of the
specification's CKO_ constants.

| Value | Description |
|---|---|
| `data` | CKO_DATA: bytes an application stored |
| `certificate` | CKO_CERTIFICATE: an X.509 certificate |
| `public_key` | CKO_PUBLIC_KEY: the public half of a key pair |
| `private_key` | CKO_PRIVATE_KEY: a private key, which stays on the token |
| `secret_key` | CKO_SECRET_KEY: a symmetric key |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    session->generate(crypto::x509::key_kind::p256, {.label = "a"});
    auto keys = session->objects(crypto::pkcs11::object_class::private_key);
    println("{}", keys->size());
}
```

Output:

```text
1
```

## See also

- [object](pkcs11-object.md), [session::objects](pkcs11-session/objects.md)
- [sgcl::crypto::pkcs11](pkcs11.md)
