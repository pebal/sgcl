[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::verify_options

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    struct verify_options {
        x509::verify_options chain;
        x509::chain certificates;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::verify_options` is how a [token](tsp-token/README.md) and a [response](tsp-response/README.md)
are verified: the TSA's chain under x509's options, its time the token's own genTime unless `chain.time` names another,
its key usage always timeStamping.

## Member objects

| Member | Description |
|---|---|
| `chain` | the roots (nullopt: the system's), the intermediates, the time ([x509::verify_options](x509-verify_options.md)); `key_usages` is replaced by timeStamping |
| `certificates` | the TSA's certificate and intermediates when the token does not carry them |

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
    println("{}", token->verify(string("contract.pdf bytes").as_span(), {.chain = {.roots = roots}})
                      .has_value());
}
```

Output:

```text
true
```

## See also

- [token::verify](tsp-token/verify.md)
- [sgcl::crypto::tsp](tsp.md)
