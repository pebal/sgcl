[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::failure

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    enum class failure : uint8_t { none, bad_alg, bad_request, bad_data_format, time_not_available, unaccepted_policy,
                                   unaccepted_extension, add_info_not_available, system_failure };
}
```

`sgcl::crypto::tsp::failure` is the failure a rejected [response](tsp-response/README.md) names: the first of the
bits of its PKIFailureInfo that RFC 3161 defines.

| Value | Description |
|---|---|
| `none` | no failure named |
| `bad_alg` | an algorithm the TSA does not take (the imprint's hash: SHA-1) |
| `bad_request` | a request the TSA does not grant |
| `bad_data_format` | a request that does not read |
| `time_not_available` | the TSA has no time source |
| `unaccepted_policy` | a policy the TSA does not stamp under |
| `unaccepted_extension` | an extension the TSA does not take |
| `add_info_not_available` | information the TSA needs and has not |
| `system_failure` | the TSA failed |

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
    crypto::tsp::request req(string("data").as_span(), {.policy = "1.2.3"});
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1"}).value();
    auto resp = crypto::tsp::response::parse(der);
    println("{}", resp->failure() == crypto::tsp::failure::unaccepted_policy);
}
```

Output:

```text
true
```

## See also

- [status](tsp-status.md), [response::failure](tsp-response/failure.md)
- [sgcl::crypto::tsp](tsp.md)
