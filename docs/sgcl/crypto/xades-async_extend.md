[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::async_extend

```cpp
async::task<expected<string, error>> async_extend(string signed_document,
                                                  esig::sign_options o) noexcept;
```

[extend](xades-extend.md) as a task, the arguments owned.

## Parameters

| Parameter | Description |
|---|---|
| `signed_document` | the document with its XAdES signature, owned by the task |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

A task of the raised document, or of the error.

## Complexity

As [extend](xades-extend.md).

## Exceptions

None of its own: a task.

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
    auto doc = crypto::xades::sign_enveloped("<AuthTokenRequest><Challenge>20250514-CR-226FB7B000</Challenge></AuthTokenRequest>", signer, key);
    auto t = crypto::xades::async_extend(*doc, {.level = crypto::esig::level::b_t, .timestamps = stamper}).wait();
    println("{}", t.has_value());
}
```

Output:

```text
true
```

## See also

- [extend](xades-extend.md)
- [sgcl::crypto::xades](xades.md)
