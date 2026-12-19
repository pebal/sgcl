[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [token](README.md)

# sgcl::crypto::tsp::token::parse

```cpp
static expected<token, error> parse(span<const byte> der) noexcept;
```

A TimeStampToken read (DER or BER): a ContentInfo of SignedData whose content is a TSTInfo of version 1. Its
fields are read; nothing is verified.

## Parameters

| Parameter | Description |
|---|---|
| `der` | the token's bytes |

## Return value

The token, or a [crypto::error](../error/README.md): `errc::malformed` for bytes that are not one, `errc::unsupported` for an imprint of a hash the module does not have.

## Complexity

Linear in the size of the bytes.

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
    auto again = crypto::tsp::token::parse(token->raw());
    println("{}", again->serial_number() == token->serial_number());
}
```

Output:

```text
true
```

## See also

- [raw](raw.md)
- [sgcl::crypto::tsp::token](README.md)
