[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [token](README.md)

# sgcl::crypto::tsp::token::raw

```cpp
slice<const byte> raw() const noexcept;
```

The token's bytes, the ContentInfo: what is stored beside the data or put in a signature's unsigned attributes. A view of the token's own copy, valid while the token lives.

## Parameters

None.

## Return value

The value.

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
    crypto::tsp::request req(string("contract.pdf bytes").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1"}).value();
    auto token = crypto::tsp::response::parse(der)->verify(req, {.chain = {.roots = roots}});
    println("{}", crypto::tsp::token::parse(token->raw()).has_value());
}
```

Output:

```text
true
```

## See also

- [verify](verify.md)
- [sgcl::crypto::tsp::token](README.md)
