[sgcl](../../README.md) › [crypto](../README.md) › [p256](../p256.md) › [public_key](README.md)

# sgcl::crypto::p256::public_key::verify

```cpp
[[nodiscard]] bool verify(span<const byte> message, span<const byte> signature) const noexcept;
```

Whether `signature`, an ECDSA-Sig-Value in DER, signs `message` (bytes, a text through its `as_span()`) under this
key, the form every verifying key of the module has ([family::verifier](../family/verifier.md)): the message's
digest by the curve's own hash — SHA-256 for P-256, SHA-384 for P-384, SHA-512 for P-521 — checked as
[verify_digest](verify_digest.md) checks it. What [private_key::sign](../p256-private_key/sign.md) gives verifies; a
signature of another form (r ‖ s, a DER that is not strict), of another key, of another message or of a digest of
another hash is `false`, never an exception.

`p384::public_key::verify` and `p521::public_key::verify` check with their curves' hashes.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the signed message, its bytes as given (a text through `as_span()`) |
| `signature` | the signature in DER |

## Return value

`true` when the signature verifies.

## Complexity

Linear in the size of `message` (its hash), then one verification: two multiplications of points.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    auto signature = key.sign(string("release 1.4.2").as_span());
    crypto::p256::public_key pub = key.public_key();
    println("{} {}", pub.verify(string("release 1.4.2").as_span(), signature),
            pub.verify(string("release 1.4.3").as_span(), signature));

    // a signature of SHA-512 of the message is not one of P-256's form
    auto other = key.sign_digest(crypto::sha512::of("release 1.4.2"));
    println("{}", pub.verify(string("release 1.4.2").as_span(), other));
    println("{}", pub.verify(string("release 1.4.2").as_span(), vector<byte>(3)));
}
```

Output:

```text
true false
false
false
```

## See also

- [private_key::sign](../p256-private_key/sign.md): the signature it checks
- [verify_digest](verify_digest.md): a digest the program made
- [family::verifier](../family/verifier.md): what every verifying key's `verify` checks
- [sgcl::crypto::p256::public_key](README.md)
