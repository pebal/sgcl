[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::respond_options

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    struct respond_options {
        string policy;
        optional<time::datetime> time;
        optional<duration> accuracy;
        bool ordering = false;
        x509::chain certificates;
        vector<string> policies;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::respond_options` is what the TSA's [respond](tsp-respond.md) answers with.

## Member objects

| Member | Description |
|---|---|
| `policy` | the TSA's policy, an OID: required (RFC 3161), `std::invalid_argument` when empty |
| `time` | genTime; nullopt: now |
| `accuracy` | how far genTime may be from the true time (seconds, millis, micros); nullopt: not written |
| `ordering` | the tokens of this TSA ordered by genTime alone |
| `certificates` | intermediates put in the token beside the TSA's certificate when the request asks for it |
| `policies` | other policies a request may name; a request naming another one is rejected (unacceptedPolicy) |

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
    crypto::tsp::request req(string("data").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1",
                                     .accuracy = duration(std::chrono::milliseconds(500)),
                                     .ordering = true}).value();
    auto token = crypto::tsp::response::parse(der)->token();
    println("{} {}", token->accuracy()->milliseconds(), token->ordering());
}
```

Output:

```text
500 true
```

## See also

- [respond](tsp-respond.md)
- [sgcl::crypto::tsp](tsp.md)
