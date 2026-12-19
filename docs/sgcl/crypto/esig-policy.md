[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::policy

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    struct policy {
        string id;
        hash_id hash = hash_id::sha256;
        vector<byte> digest;
        string uri;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::policy` is a signature policy the signer names (the explicit policy of the forms once called
EPES): its identifier and the hash of the policy document, so that the document a verifier fetches is the one
signed under. Written as signature-policy-identifier, SignaturePolicyIdentifier, sigPId; read back into the
[report](esig-report.md). The policy itself is not processed by verify.

## Member objects

| Member | Description |
|---|---|
| `id` | the policy's OID, as text ("1.2.3.4") |
| `hash` | the hash of `digest` (SHA-256 by default) |
| `digest` | the hash of the policy document |
| `uri` | where the document is (SPuri, SPURI, spURI); empty: none written |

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
    crypto::esig::policy p{.id = "1.2.3.4", .digest = vector<byte>(32, byte{7}), .uri = "https://example.test/policy"};
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key, {.policy = p});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->signatures[0].policy->id, v->signatures[0].policy->uri);
}
```

Output:

```text
1.2.3.4 https://example.test/policy
```

## See also

- [sign_options](esig-sign_options.md), [report](esig-report.md)
- [sgcl::crypto::esig](esig.md)
