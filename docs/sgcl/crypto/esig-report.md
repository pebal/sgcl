[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::report

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    struct report {
        esig::level level = level::b_b;
        x509::chain signer;
        optional<time::datetime> signing_time;
        optional<time::datetime> proven_time;
        vector<esig::timestamp> timestamps;
        esig::commitment commitment = commitment::none;
        vector<string> roles;
        optional<esig::place> place;
        optional<esig::policy> policy;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::report` is what the verification of one signature established: the level it reaches, the
signer's verified chain, the times, the time-stamps, and the signed properties as the signer wrote them.

## Member objects

| Member | Description |
|---|---|
| `level` | the highest [level](esig-level.md) the signature verifies at |
| `signer` | the signer's chain, its certificate first: verified at `proven_time` when there is one, else at the options' `at` |
| `signing_time` | the time the signer claims |
| `proven_time` | the earliest valid signature time-stamp's time: the signature existed then |
| `timestamps` | the [time-stamps](esig-timestamp.md) verified, the archive ones first |
| `commitment` | the [commitment](esig-commitment.md) type |
| `roles` | the roles the signer claims |
| `place` | where the signer says it signed |
| `policy` | the signature [policy](esig-policy.md) named |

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
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key,
                                 {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    const auto& r = v->signatures[0];
    println("{} {}", r.signer[0].subject().common_name(), r.proven_time.has_value());
}
```

Output:

```text
Jan Kowalski true
```

## See also

- [verify_options](esig-verify_options.md)
- [sgcl::crypto::esig](esig.md)
