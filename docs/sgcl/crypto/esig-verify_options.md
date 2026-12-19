[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::verify_options

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    struct verify_options {
        x509::verify_options chain;
        x509::verify_options timestamps;
        optional<time::datetime> at;
        esig::level require = level::b_b;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::verify_options` is how a signature is verified: the anchors of the signer's chain and of the
TSAs', the time of the validation, the level a signature has to reach. The trusted lists of the EU (ETSI TS 119 612)
are not read: the anchors are the program's.

## Member objects

| Member | Description |
|---|---|
| `chain` | the signer's roots and intermediates ([x509::verify_options](x509-verify_options.md)); its time is the proven time or `at` |
| `timestamps` | the TSAs' roots and intermediates; no roots given: `chain`'s |
| `at` | the time of the validation; nullopt: now |
| `require` | the lowest [level](esig-level.md) accepted: a signature below it is `errc::verification`, the reason named |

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
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}, .require = crypto::esig::level::b_t});
    println("{}", v.error().message());
}
```

Output:

```text
sgcl::crypto::cades: the signature is of level B-B, below the B-T required: no signature time-stamp
```

## See also

- [report](esig-report.md)
- [sgcl::crypto::esig](esig.md)
