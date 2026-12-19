[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::extend_detached

```cpp
expected<string, error> extend_detached(const string& signature, span<const byte> data,
                                        const esig::sign_options& o);
```

[extend](xades-extend.md) of a detached signature, its data given: the ArchiveTimeStamp's input holds it.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a detached XAdES signature |
| `data` | the data it signs |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

The raised signature, or the error.

## Complexity

Linear in the sizes, and a time-stamp per level added.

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
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.67295.1.1"});
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::xades::sign_detached(string("%PDF-1.7").as_span(), "umowa.pdf", signer, key);
    auto t =
        crypto::xades::extend_detached(*s, string("%PDF-1.7").as_span(),
                                       {.level = crypto::esig::level::b_t, .timestamps = stamper});
    println("{}", crypto::xades::verify_detached(*t, string("%PDF-1.7").as_span(),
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

- [extend](xades-extend.md)
- [sgcl::crypto::xades](xades.md)
