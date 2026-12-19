[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::verified

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    struct verified {
        time::datetime time;
        x509::chain tsa;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::verified` is what a verified token establishes.

## Member objects

| Member | Description |
|---|---|
| `time` | genTime: when the data existed, to the microsecond the TSA wrote |
| `tsa` | the TSA's verified chain, its certificate first |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a TSA of its own: a CA and a time-stamping certificate it issued
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    crypto::tsp::request req(string("contract.pdf bytes").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1"}).value();
    auto token = crypto::tsp::response::parse(der)->verify(req, {.chain = {.roots = roots}});
    auto v = token->verify(string("contract.pdf bytes").as_span(), {.chain = {.roots = roots}});
    println("{}", v->tsa[0].subject().common_name());
}
```

Output:

```text
Test TSA
```

## See also

- [token::verify](tsp-token/verify.md)
- [sgcl::crypto::tsp](tsp.md)
