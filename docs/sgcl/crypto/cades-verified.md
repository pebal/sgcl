[sgcl](../README.md) › [crypto](README.md) › [cades](cades.md)

# sgcl::crypto::cades::verified

```cpp
#include <sgcl/crypto/cades.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::cades {
    struct verified {
        vector<esig::report> signatures;
        vector<byte> content;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::cades::verified` is what the verification of a CAdES signature gives.

## Member objects

| Member | Description |
|---|---|
| `signatures` | a [report](esig-report.md) per SignerInfo |
| `content` | the attached content, verified (empty for a detached signature) |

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
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key);
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->signatures.size(), v->content.size());
}
```

Output:

```text
1 5
```

## See also

- [verify](cades-verify.md)
- [sgcl::crypto::cades](cades.md)
