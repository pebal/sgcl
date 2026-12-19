[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::verified

```cpp
#include <sgcl/crypto/xmldsig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::xmldsig {
    struct verified {
        encoding::xml document;
        encoding::xml signature;
        vector<encoding::xml> references;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What a [verify](xmldsig-verify.md) establishes: the document as it was read, its Signature element, and per
Reference the element the signature covers — what a program reads, and nothing beside it.

## Member objects

| Member | Description |
|---|---|
| `document` | the document element of the document read |
| `signature` | the `ds:Signature` element verified |
| `references` | per Reference of the SignedInfo, in their order, the element it covers: the document element for `URI=""` (the processing instructions around it are signed with it), the element of the ID for `URI="#id"` |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    string document = "<Invoice ID=\"inv-1\"><Issuer>ACME</Issuer><Total>42.00</Total></Invoice>";
    auto r = crypto::xmldsig::verify(crypto::xmldsig::sign_enveloped(document, key).value(), key.public_key());
    println("{} {} {}", r->document.name(), r->signature.local_name(), r->references.size());
}
```

Output:

```text
Invoice Signature 1
```

## See also

- [sgcl::crypto::xmldsig](xmldsig.md)
