[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::verify_options

```cpp
#include <sgcl/crypto/xmldsig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::xmldsig {
    struct verify_options {
        string signature_of;
        vector<string> id_attributes = vector<string>{"ID", "Id", "id"};
        size_t max_references = 16;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [verify](xmldsig-verify.md) checks.

## Member objects

| Member | Description |
|---|---|
| `signature_of` | the ID of the element whose `ds:Signature` child is verified (a SAML Assertion's); empty, the default: the document element's |
| `id_attributes` | the attributes an element's ID is read from: `ID` (SAML), `Id` (WS-Security, UBL), `id` |
| `max_references` | the most References one SignedInfo may hold; more is `errc::unsupported`; 16 by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    // an assertion signed inside a response that is not
    string assertion = "<Assertion ID=\"a1\"><Subject>alice</Subject></Assertion>";
    string signed_assertion = crypto::xmldsig::sign_enveloped(assertion, key, {.id = "a1"}).value();
    string response = "<Response>" + signed_assertion + "</Response>";
    auto r = crypto::xmldsig::verify(response, key.public_key(), {.signature_of = "a1"});
    println("{}", r->references.front().child("Subject").text());
}
```

Output:

```text
alice
```

## See also

- [sgcl::crypto::xmldsig](xmldsig.md)
