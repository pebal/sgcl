[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::verify_detached

```cpp
[[nodiscard]] expected<void, error> verify_detached(string_view signature, span<const byte> data,    // (1)
                                                    const rsa::public_key& key);
[[nodiscard]] expected<void, error> verify_detached(string_view signature, span<const byte> data,    // (2)
                                                    const p256::public_key& key);
[[nodiscard]] expected<void, error> verify_detached(string_view signature, span<const byte> data,    // (3)
                                                    const x509::certificate& signer);
```

Verifies a detached `ds:Signature` over `data`: the signature of its canonical SignedInfo under (1) an RSA key, (2) a
P-256 key, (3) a certificate's, then its one Reference's SHA-256 against the data's. `[[nodiscard]]`.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | the Signature element, XML text, read where it lies and not kept |
| `data` | the bytes it signs |
| `key` | the signer's public key |
| `signer` | the signer's certificate |

## Return value

Nothing, or an [error](error/README.md): [errc::verification](errc.md) for a signature or a digest that does not
match; [errc::unsupported](errc.md) for an algorithm or a Reference with transforms; [errc::malformed](errc.md) for
what is not a Signature.

## Complexity

Linear in `data.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    string sig = crypto::xmldsig::sign_detached(string("payload").as_span(), "data.bin", key);
    println("{}",
            crypto::xmldsig::verify_detached(sig, string("payload").as_span(), key.public_key())
                .has_value());
}
```

Output:

```text
true
```

## See also

- [sign_detached](xmldsig-sign_detached.md): the other way
- [sgcl::crypto::xmldsig](xmldsig.md)
