[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [response](README.md)

# sgcl::crypto::tsp::response::token

```cpp
optional<tsp::token> token() const noexcept;
```

The token, when the response carries one: read, not verified ([verify](verify.md) verifies it for its request).

## Parameters

None.

## Return value

The token, or nullopt.

## Complexity

Constant.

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
    println("{}", resp->token().has_value());
}
```

Output:

```text
false
```

## See also

- [verify](verify.md)
- [sgcl::crypto::tsp::response](README.md)
