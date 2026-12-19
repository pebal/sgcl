[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::validation_data

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    struct validation_data {
        x509::chain certificates;
        vector<x509::ocsp_response> ocsp;
        vector<x509::revocation_list> crls;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::validation_data` is what level B-LT carries: the certificates, the OCSP responses and the
CRLs that validate the chains of the signer and of the TSAs. A program gives what it holds in
[sign_options](esig-sign_options.md)`::validation`, and a [revocation_source](esig-revocation_source.md) fetches the
rest; verify reads it back from the signature and checks that every certificate of the chains but the root was not
revoked at the proven time.

## Member objects

| Member | Description |
|---|---|
| `certificates` | the CA certificates (and the TSAs') |
| `ocsp` | OCSP responses (RFC 6960) |
| `crls` | CRLs (RFC 5280) |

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
    crypto::esig::validation_data data;
    data.certificates.push_back(ca);
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key, {.validation = data});
    println("{}", s.has_value());
}
```

Output:

```text
true
```

## See also

- [revocation_source](esig-revocation_source.md), [sign_options](esig-sign_options.md)
- [sgcl::crypto::esig](esig.md)
