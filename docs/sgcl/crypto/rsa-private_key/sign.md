[sgcl](../../README.md) › [crypto](../README.md) › [rsa](../rsa.md) › [private_key](README.md)

# sgcl::crypto::rsa::private_key::sign

```cpp
vector<byte> sign(span<const byte> message) const;                // (1)
vector<byte> sign(hash_id id, span<const byte> message) const;    // (2)
```

Returns the PKCS #1 v1.5 signature (RFC 8017 §8.2.1) of `message`, hashed here: [sign_digest](sign_digest.md) of its
digest, what Go's `SignPKCS1v15` takes hashed. The message is bytes or a text; its digest is made on the stack.
Deterministic, as the scheme is: the same key and message give the same signature.

1. With SHA-256: `sign(hash_id::sha256, message)`, JWS's RS256, the form every signing key of the module has
   ([family::signer](../family/signer.md)), which [public_key::verify(message, signature)](../rsa-public_key/verify.md)
   checks. PKCS #1 v1.5 with SHA-256 is the default because it is what the protocols that sign with RSA take by
   default: X.509's `sha256WithRSAEncryption` (and [x509::signing_key](../x509-signing_key/README.md)'s own default),
   JWT's RS256, DKIM's `rsa-sha256`, ACME's RS256; and it is deterministic, as Ed25519 is. PSS,
   [sign_pss](sign_pss.md), is the form for TLS 1.3 and for a new protocol that asks for it.
2. With the hash `id` names.

## Parameters

| Parameter | Description |
|---|---|
| `id` | (2) the hash of the message |
| `message` | the bytes or the text to sign |

## Return value

The signature, [size](size.md) bytes.

## Complexity

Linear in the size of the message for its digest, then as [sign_digest](sign_digest.md): cubic in the bits of the
modulus.

## Exceptions

- (2) `invalid_argument` when `id` is not a [hash_id](../hash_id.md) the module has, or the key is too small for the
  hash's encoding (never at 1024 bits and more).
- `logic_error` when the key was moved from.
- `runtime_error` when the signature does not verify with the public key: a fault in the computation, the signature
  withheld.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto pem = crypto::read_secret("tests/net/tls_testdata/rsa.key");  // the tree's test key
    crypto::rsa::private_key key = crypto::rsa::private_key::from_pem(pem);

    auto sig = key.sign(crypto::hash_id::sha256, string("release 1.0").as_span());
    println("{}...", encoding::hex::encode(sig.as_slice().subslice(0, 16)));
    auto digest = crypto::sha256::of("release 1.0");
    println("{}", sig == key.sign_digest(crypto::hash_id::sha256, digest));
    println("{}",
            key.public_key().verify(crypto::hash_id::sha256, string("release 1.0").as_span(), sig));

    // the form of every signing key: RS256
    println("{}", key.sign(string("release 1.0").as_span()) == sig);
    println("{}", key.public_key().verify(string("release 1.0").as_span(),
                                          key.sign(crypto::hash_id::sha512,
                                                   string("release 1.0").as_span())));
}
```

Output:

```text
7848b25e0093759a5cc0ff74608cba5c...
true
true
true
false
```

## See also

- [public_key::verify](../rsa-public_key/verify.md): checks the signature
- [sign_pss](sign_pss.md): the PSS signature of a message
- [family::signer](../family/signer.md): what every signing key's `sign` signs with
- [sign_digest](sign_digest.md): the signature of a digest made by the program
- [sgcl::crypto::rsa::private_key](README.md)
