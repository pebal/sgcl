[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::verify_detached

```cpp
[[nodiscard]] expected<verified, error> verify_detached(const string& signature,
                                                        span<const byte> data,
                                                        const esig::verify_options& o = {});
```

[verify](xades-verify.md) of a detached signature: its one Reference outside the document over the data given.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a detached XAdES signature: a `string`, which the XML reader of its canonical form keeps for the call, so other text is made one at the call |
| `data` | the data it signs |
| `o` | the anchors, the time, the level required |

## Return value

What was established (no `references`: the data is the caller's), or the error.

## Complexity

Linear in the sizes.

## Exceptions

None: what does not verify is an error value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA and a signer it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::xades::sign_detached(string("%PDF-1.7").as_span(), "umowa.pdf", signer, key);
    println("{}", crypto::xades::verify_detached(*s, string("%PDF-1.6").as_span(),
                                                 {.chain = {.roots = roots}})
                      .has_value());
}
```

Output:

```text
false
```

## See also

- [verify](xades-verify.md)
- [sgcl::crypto::xades](xades.md)
