[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::extend_detached

```cpp
expected<string, error> extend_detached(const string& signature, span<const byte> payload,
                                        const esig::sign_options& o);
```

[extend](jades-extend.md) of a detached signature, its payload given: the arcTst's input holds it.

## How it works

As [extend](jades-extend.md#how-it-works): nothing of the signature is verified, the etsiU array and the arrays of
B-LT's anyValData are each made in one step, nothing copied per element, and the raised signature is written once,
without the payload. The payload is read only at `b_lta`: its base64url form made once and hashed in parts with the
protected header, the signature and the etsiU elements, an input never built.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a detached JAdES signature |
| `payload` | the data it signs |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

The raised serialization, or the error of [extend](jades-extend.md): `errc::unsupported` for a general serialization
of several signatures, more than 64 among them.

## Complexity

Linear in the sizes: each etsiU element read in a fixed number of passes and written once, the payload encoded and hashed once, at B-LTA. A time-stamp per level added.

## Exceptions

`std::invalid_argument` for a level of `b_t` or above without `o.timestamps`.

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
    auto s = crypto::jades::sign_detached(string("payload").as_span(), signer, key);
    auto t =
        crypto::jades::extend_detached(*s, string("payload").as_span(),
                                       {.level = crypto::esig::level::b_t, .timestamps = stamper});
    println("{}", crypto::jades::verify_detached(*t, string("payload").as_span(),
                                                 {.chain = {.roots = roots}})
                      ->signatures[0]
                      .proven_time.has_value());
}
```

Output:

```text
true
```

## See also

- [extend](jades-extend.md)
- [sgcl::crypto::jades](jades.md)
