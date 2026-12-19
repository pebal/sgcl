[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::verified

```cpp
#include <sgcl/crypto/jades.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::jades {
    struct verified {
        vector<esig::report> signatures;
        vector<byte> payload;
        encoding::json header;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::jades::verified` is what the verification of a JAdES signature gives.

## Member objects

| Member | Description |
|---|---|
| `signatures` | a [report](esig-report.md) per signature (a general JSON serialization may hold several) |
| `payload` | the payload, verified (the detached one as given) |
| `header` | the first signature's protected header ([encoding::json](../encoding/json/README.md)) |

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
    auto s = crypto::jades::sign(string("payload").as_span(), signer, key);
    auto v = crypto::jades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->header["x5c"].size(), v->payload.size());
}
```

Output:

```text
1 7
```

## See also

- [verify](jades-verify.md)
- [sgcl::crypto::jades](jades.md)
