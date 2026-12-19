[sgcl](../README.md) › [crypto](README.md) › [pkcs11](pkcs11.md)

# sgcl::crypto::pkcs11::generate_options

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    struct generate_options {
        string label;
        vector<byte> id;
        size_t bits = 3072;
        bool token = true;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::generate_options` is what [session::generate](pkcs11-session/generate.md) makes a key pair
with.

## Member objects

| Member | Description |
|---|---|
| `label` | CKA_LABEL of both halves |
| `id` | CKA_ID of both halves; empty: the SHA-1 of the public key's value (an RSA modulus, an EC point), as OpenSC and p11-kit make it |
| `bits` | an RSA modulus's size; 3072 by default |
| `token` | CKA_TOKEN: kept on the device (true, the default) or gone with the session |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::rsa, {.label = "tls", .bits = 2048, .token = false});
    println("{} {}", key->label(), key->id().size());
}
```

Output:

```text
tls 20
```

## See also

- [session::generate](pkcs11-session/generate.md)
- [sgcl::crypto::pkcs11](pkcs11.md)
