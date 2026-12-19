[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::verify_detached

```cpp
[[nodiscard]] expected<verified, error> verify_detached(string_view signature,
                                                        span<const byte> payload,
                                                        const esig::verify_options& o = {});
```

[verify](jades-verify.md) of a detached signature over the payload given. A signature that carries a payload of
its own: `errc::malformed`.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a detached JAdES signature, read where it lies and not kept |
| `payload` | the data it signs |
| `o` | the anchors, the time, the level required |

## Return value

What was established, its `payload` the one given, or the error of [verify](jades-verify.md): `errc::unsupported`
for a general serialization of more than 64 signatures among them.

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
    auto s = crypto::jades::sign_detached(string("payload").as_span(), signer, key);
    println("{}", crypto::jades::verify_detached(*s, string("Payload").as_span(),
                                                 {.chain = {.roots = roots}})
                      .has_value());
}
```

Output:

```text
false
```

## See also

- [verify](jades-verify.md)
- [sgcl::crypto::jades](jades.md)
