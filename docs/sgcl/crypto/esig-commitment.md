[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::commitment

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    enum class commitment : uint8_t { none, proof_of_origin, proof_of_receipt, proof_of_delivery, proof_of_sender,
                                      proof_of_approval, proof_of_creation };
}
```

`sgcl::crypto::esig::commitment` is a commitment type of ETSI TS 119 172-1: what the signer commits to by signing.
CAdES writes it as commitment-type-indication (the OIDs 1.2.840.113549.1.9.16.6.1 to .6), XAdES as
CommitmentTypeIndication (`http://uri.etsi.org/01903/v1.2.2#ProofOfOrigin` ...), JAdES as srCms
(`urn:oid:1.2.840.113549.1.9.16.6.1` ...).

| Value | Description |
|---|---|
| `none` | none written; none read |
| `proof_of_origin` | the signer created, approved and sent the data |
| `proof_of_receipt` | the signer received the data |
| `proof_of_delivery` | a trusted service delivered the data to the recipient |
| `proof_of_sender` | the entity sent the data, not necessarily created it |
| `proof_of_approval` | the signer approved the data |
| `proof_of_creation` | the signer created the data, not necessarily approved or sent it |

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
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key,
                                 {.commitment = crypto::esig::commitment::proof_of_approval});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].commitment == crypto::esig::commitment::proof_of_approval);
}
```

Output:

```text
true
```

## See also

- [sign_options](esig-sign_options.md), [report](esig-report.md)
- [sgcl::crypto::esig](esig.md)
