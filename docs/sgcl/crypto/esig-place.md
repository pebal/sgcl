[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::place

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    struct place {
        string street;
        string city;
        string postal_code;
        string region;
        string country;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::place` is where the signature was made, as the signer claims it: signer-location,
SignatureProductionPlaceV2, sigPl. The fields left empty are not written.

## Member objects

| Member | Description |
|---|---|
| `street` | the street address |
| `city` | the city (locality) |
| `postal_code` | the postal code |
| `region` | the state or province |
| `country` | the country, ISO 3166 alpha-2 ("PL") |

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
                                 {.place = crypto::esig::place{.city = "Kraków", .country = "PL"}});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->signatures[0].place->city, v->signatures[0].place->country);
}
```

Output:

```text
Kraków PL
```

## See also

- [sign_options](esig-sign_options.md), [report](esig-report.md)
- [sgcl::crypto::esig](esig.md)
