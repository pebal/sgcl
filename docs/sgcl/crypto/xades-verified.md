[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::verified

```cpp
#include <sgcl/crypto/xades.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::xades {
    struct verified {
        vector<esig::report> signatures;
        encoding::xml document;
        encoding::xml signature;
        vector<encoding::xml> references;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::xades::verified` is what the verification of a XAdES signature gives.

## Member objects

| Member | Description |
|---|---|
| `signatures` | one [report](esig-report.md): the Signature checked |
| `document` | the document as parsed |
| `signature` | its ds:Signature element |
| `references` | the nodes the data References cover (the document element for `URI=""`, the ds:Object of an enveloping signature): read these |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA and a signer it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto doc = crypto::xades::sign_enveloped("<AuthTokenRequest><Challenge>20250514-CR-226FB7B000</Challenge></AuthTokenRequest>", signer, key);
    auto v = crypto::xades::verify(*doc, {.chain = {.roots = roots}});
    println("{} {}", v->signature.local_name(), v->references.size());
}
```

Output:

```text
Signature 1
```

## See also

- [verify](xades-verify.md)
- [sgcl::crypto::xades](xades.md)
