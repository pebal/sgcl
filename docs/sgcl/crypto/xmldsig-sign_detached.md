[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::sign_detached

```cpp
string sign_detached(span<const byte> data, string_view uri, const rsa::private_key& key,     // (1)
                     const sign_options& o = {});
string sign_detached(span<const byte> data, string_view uri, const p256::private_key& key,    // (2)
                     const sign_options& o = {});
```

A detached `ds:Signature` element over `data`, which is kept elsewhere: one Reference of `URI=uri` without transforms,
the SHA-256 of the octets as they are, and the signature of the canonical SignedInfo (1) by RSA-SHA256, (2) by
ECDSA-SHA256 on P-256. `o.certificate` goes into KeyInfo; `o.id` and `o.insert_after` play no part.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes signed |
| `uri` | the name the Reference gives them |
| `key` | the signer's private key |
| `o` | the certificate for KeyInfo |

## Return value

The Signature element, as text.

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
    string contract = "the terms";
    string sig = crypto::xmldsig::sign_detached(contract.as_span(), "contract.txt", key);
    println("{}", crypto::xmldsig::verify_detached(sig, contract.as_span(), key.public_key())
                      .has_value());
    println("{}",
            crypto::xmldsig::verify_detached(sig, string("other terms").as_span(), key.public_key())
                .error()
                .message());
}
```

Output:

```text
true
xmldsig: the data's digest does not match the Reference's
```

## See also

- [verify_detached](xmldsig-verify_detached.md): the other way
- [sgcl::crypto::xmldsig](xmldsig.md)
