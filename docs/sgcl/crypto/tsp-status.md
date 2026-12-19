[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::status

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    enum class status : uint8_t { granted, granted_with_mods, rejection, waiting, revocation_warning, revocation_notification };
}
```

`sgcl::crypto::tsp::status` is the PKIStatus of a [response](tsp-response/README.md) (RFC 3161 §2.4.2).

| Value | Description |
|---|---|
| `granted` | a token, as asked |
| `granted_with_mods` | a token, of what the TSA changed |
| `rejection` | no token: the [failure](tsp-failure.md) says why |
| `waiting` | not yet (RFC 3161 defines no way to ask again) |
| `revocation_warning` | a revocation of the TSA's certificate is coming |
| `revocation_notification` | the TSA's certificate is revoked |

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
                                    {.policy = "1.3.6.1.4.1.67295.1.1"}).value();
    println("{}", crypto::tsp::response::parse(der)->status() == crypto::tsp::status::rejection);
}
```

Output:

```text
true
```

## See also

- [failure](tsp-failure.md), [response::status](tsp-response/status.md)
- [sgcl::crypto::tsp](tsp.md)
