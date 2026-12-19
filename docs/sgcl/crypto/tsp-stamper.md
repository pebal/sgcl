[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::stamper

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    using stamper = function<async::task<expected<token, error>>(request)>;
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::stamper` is what gets a [token](tsp-token/README.md) for a [request](tsp-request/README.md): a TSA
in the program ([local_stamper](tsp-local_stamper.md)), or one reached over HTTP. The advanced signatures (`cades`,
`xades`, `jades`) take one for their levels T and LTA; it returns a task, so a signature made in a task does not
block a worker, and the blocking forms wait on it. A program may write its own: any callable of the signature.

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
    crypto::tsp::stamper stamp = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    auto token = stamp(crypto::tsp::request(string("data").as_span())).wait();
    println("{}", token->verify(string("data").as_span(), {.chain = {.roots = roots}}).has_value());
}
```

Output:

```text
true
```

## See also

- [local_stamper](tsp-local_stamper.md)
- [sgcl::crypto::tsp](tsp.md)
