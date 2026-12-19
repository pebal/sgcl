[sgcl](../../README.md) › [crypto](../README.md) › [p256](../p256.md) › [private_key](README.md)

# sgcl::crypto::p256::private_key::sign

```cpp
vector<byte> sign(span<const byte> message) const;
```

Signs a message, bytes or a text through its `as_span()`, the form every signing key of the module has
([family::signer](../family/signer.md)): the message's digest by the curve's own hash — SHA-256 for P-256, SHA-384
for P-384, SHA-512 for P-521, as TLS 1.3 pairs them (`ecdsa_secp256r1_sha256` …) and JWS names them (ES256, ES384,
ES512) — signed as [sign_digest](sign_digest.md) signs it: hedged, RFC 6979's k with fresh random bytes added, so
two signatures of one message differ. The signature is an ECDSA-Sig-Value in DER, as Go's `ecdsa.SignASN1` of the
hash gives it, what [public_key::verify](../p256-public_key/verify.md) checks. An empty message is signed: its
digest is not empty.

`p384::private_key::sign` and `p521::private_key::sign` sign the same way with their curves' hashes.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message, its bytes as given (a text through `as_span()`) |

## Return value

The signature in DER, at most `max_signature_size` bytes (72 on P-256, 104 on P-384, 140 on P-521).

## Complexity

Linear in the size of `message` (its hash), then one multiplication of the base point and an inverse.

## Exceptions

`logic_error` when the key was moved from.

## Notes

A digest of another hash, or a deterministic signature, is [sign_digest](sign_digest.md)'s: `sign(m)` is
`sign_digest(sha256::of(m))` on P-256. Everything that touches the secret runs in constant time, as there.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p384::private_key::generate();
    auto signature = key.sign(string("release 1.4.2").as_span());
    println("{}", key.public_key().verify(string("release 1.4.2").as_span(), signature));
    println("{}", key.public_key().verify_digest(crypto::sha384::of("release 1.4.2"), signature));
    println("{}", signature == key.sign(string("release 1.4.2").as_span()));
    println("{}", key.public_key().verify({}, key.sign({})));
}
```

Output:

```text
true
true
false
true
```

## See also

- [p256::public_key::verify](../p256-public_key/verify.md): checks it
- [sign_digest](sign_digest.md): a digest the program made, and the deterministic signature
- [family::signer](../family/signer.md): what every signing key's `sign` signs with
- [sgcl::crypto::p256::private_key](README.md)
