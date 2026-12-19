[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::sign_options

```cpp
#include <sgcl/crypto/xmldsig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::xmldsig {
    struct sign_options {
        string id;
        string insert_after;
        optional<x509::certificate> certificate;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [sign_enveloped](xmldsig-sign_enveloped.md) and [sign_detached](xmldsig-sign_detached.md) write besides the
signature.

## Member objects

| Member | Description |
|---|---|
| `id` | sign_enveloped: the document element's ID (its `ID`, `Id` or `id`), the Reference `URI="#id"`; empty, the default: `URI=""`, the whole document |
| `insert_after` | sign_enveloped: the local name of the document element's child the Signature goes after (SAML's `Issuer`); empty: the last child |
| `certificate` | the signer's certificate, written into KeyInfo's X509Data for a verifier to choose a key by; none by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    string document = "<Invoice ID=\"inv-1\"><Issuer>ACME</Issuer><Total>42.00</Total></Invoice>";
    auto s = crypto::xmldsig::sign_enveloped(document, key, {.id = "inv-1", .insert_after = "Issuer"}).value();
    println("{}", s.find("<Issuer>ACME</Issuer><ds:Signature") != string::npos);
    println("{}", s.find("URI=\"#inv-1\"") != string::npos);
}
```

Output:

```text
true
true
```

## See also

- [sgcl::crypto::xmldsig](xmldsig.md)
