[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::timestamp_kind

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    enum class timestamp_kind : uint8_t { content, signature, archive };
}
```

`sgcl::crypto::esig::timestamp_kind` is what a [timestamp](esig-timestamp.md) of a report stamped.

| Value | Description |
|---|---|
| `content` | the signed data, before signing (not written by the module) |
| `signature` | the signature value: level B-T |
| `archive` | the signature and its validation data: level B-LTA |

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
    println("{}", v->signatures[0].timestamps[0].kind == crypto::esig::timestamp_kind::signature);
}
```

Output:

```text
true
```

## See also

- [timestamp](esig-timestamp.md)
- [sgcl::crypto::esig](esig.md)
