[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::revocation_source

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    using revocation_source = function<async::task<expected<validation_data, error>>(x509::chain)>;
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::revocation_source` is what fetches the validation data of a chain (the certificate first) for
level B-LT: OCSP and CRLs over the network, or the program's own. Called once per chain (the signer's, the TSAs'),
after what [sign_options](esig-sign_options.md)`::validation` holds; its error ends the signature with that error.
It returns a task, so a signature made in a task does not block a worker. Crypto has no network: a fetcher over
HTTP is a function the program writes or the network module gives.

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
    crypto::esig::revocation_source none = [](crypto::x509::chain) -> async::task<expected<crypto::esig::validation_data, crypto::error>> {
        co_return crypto::esig::validation_data{};
    };
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key,
                                 {.level = crypto::esig::level::b_lt,
                                  .timestamps = stamper,
                                  .revocation = none});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].level == crypto::esig::level::b_t);
}
```

Output:

```text
true
```

## See also

- [validation_data](esig-validation_data.md), [sign_options](esig-sign_options.md)
- [sgcl::crypto::esig](esig.md)
