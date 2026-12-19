[sgcl](../README.md) › [crypto](README.md) › [pkcs11](pkcs11.md)

# sgcl::crypto::pkcs11::object

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    struct object {
        pkcs11::object_class kind = object_class::data;
        string label;
        vector<byte> id;
        x509::key_kind key = x509::key_kind::none;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::object` is an object of a token as [session::objects](pkcs11-session/objects.md) lists it:
its class, its label and id, and the kind of a key; [session::destroy](pkcs11-session/destroy.md) takes one.

## Member objects

| Member | Description |
|---|---|
| `kind` | the class ([object_class](pkcs11-object_class.md)) |
| `label` | CKA_LABEL |
| `id` | CKA_ID: what ties a private key to its public key and its certificate |
| `key` | a key's kind ([x509::key_kind](x509-key_kind.md)); `none` for other objects and for keys of kinds the module does not have |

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
    auto all = session->objects();
    for (const auto& o : *all) {
        println("{} {}", o.label, o.key == crypto::x509::key_kind::ed25519);
    }
}
```

Output:

```text
ed true
ed true
```

## See also

- [session::objects](pkcs11-session/objects.md)
- [sgcl::crypto::pkcs11](pkcs11.md)
