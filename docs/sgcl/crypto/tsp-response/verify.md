[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [response](README.md)

# sgcl::crypto::tsp::response::verify

```cpp
[[nodiscard]] expected<tsp::token, error> verify(const request& r,
                                                 const verify_options& o = {}) const;
```

The token of the response to the request, verified: the status granted (or with modifications), the token there,
its nonce the request's, its policy the one the request named (when it named one), the TSA's certificate in it when the
request asked for it, and the token verified for the request's imprint as [token::verify](../tsp-token/verify.md)
verifies it.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the request the response answers |
| `o` | the TSA's chain's options ([verify_options](../tsp-verify_options.md)) |

## Return value

The token, or a [crypto::error](../error/README.md): `errc::verification` for a rejection (its failure and text named) and for each check that fails.

## Complexity

A chain's verification.

## Exceptions

None.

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
    // a policy the TSA does not stamp under
    crypto::tsp::request req(string("data").as_span(), {.policy = "1.2.3"});
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    auto resp = crypto::tsp::response::parse(der.value());
    println("{}", resp->verify(req, {.chain = {.roots = roots}}).error().message());
}
```

Output:

```text
sgcl::crypto::tsp: the TSA rejected the request: unacceptedPolicy: a policy this TSA does not stamp under
```

## See also

- [token::verify](../tsp-token/verify.md)
- [sgcl::crypto::tsp::response](README.md)
