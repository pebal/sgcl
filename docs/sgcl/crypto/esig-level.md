[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::level

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    enum class level : uint8_t { b_b, b_t, b_lt, b_lta };
}
```

`sgcl::crypto::esig::level` is the level of a baseline signature (ETSI EN 319 122-1, EN 319 132-1, TS 119 182-1
§6): what a signature is made at ([sign_options](esig-sign_options.md)`::level`) and what it verifies at
([report](esig-report.md)`::level`, [verify_options](esig-verify_options.md)`::require`). Each holds the one before.

| Value | Description |
|---|---|
| `b_b` | the signature with its signed properties: the signer's certificate bound, the claimed time |
| `b_t` | and a time-stamp over the signature value: it existed then (the proven time) |
| `b_lt` | and the certificates and the revocation data that validate the chains, inside the signature |
| `b_lta` | and archive time-stamps over all of it, renewed before their algorithms weaken |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA, a signer and a TSA it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.67295.1.1"});
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto stamped = crypto::cades::sign(string("Umowa").as_span(), signer, key,
                                       {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::cades::verify(*stamped, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].level == crypto::esig::level::b_t);
}
```

Output:

```text
true
```

## See also

- [sign_options](esig-sign_options.md), [report](esig-report.md)
- [sgcl::crypto::esig](esig.md)
