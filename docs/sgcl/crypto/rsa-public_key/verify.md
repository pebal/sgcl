[sgcl](../../README.md) › [crypto](../README.md) › [rsa](../rsa.md) › [public_key](README.md)

# sgcl::crypto::rsa::public_key::verify

```cpp
[[nodiscard]] bool verify(span<const byte> message,                // (1)
                          span<const byte> signature) const;
[[nodiscard]] bool verify(hash_id id, span<const byte> message,    // (2)
                          span<const byte> signature) const;
```

Checks that `signature` is the PKCS #1 v1.5 signature (RFC 8017 §8.2) of `message` under this key, the message hashed
here: [verify_digest](verify_digest.md) of its digest, what Go's `VerifyPKCS1v15` takes hashed. The message is bytes or
a text; its digest is made on the stack. A signature of another length than the modulus's, one not below n, one of
another message or hash is `false`: a verification never throws on data.

1. With SHA-256: `verify(hash_id::sha256, message, signature)`, JWS's RS256, the form every verifying key of the module
   has ([family::verifier](../family/verifier.md)), what [private_key::sign(message)](../rsa-private_key/sign.md) gives.
   A PSS signature is `false` here: [verify_pss](verify_pss.md) checks it.
2. With the hash `id` names.

## Parameters

| Parameter | Description |
|---|---|
| `id` | (2) the hash of the message |
| `message` | the bytes or the text that was signed |
| `signature` | the signature, [size](size.md) bytes |

## Return value

`true` when the signature is the key's over the message, `false` otherwise.

## Complexity

Linear in the size of the message for its digest, then as [verify_digest](verify_digest.md).

## Exceptions

- (2) `invalid_argument` when `id` is not a [hash_id](../hash_id.md) the module has.
- `logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto pem = crypto::read_secret("tests/net/tls_testdata/rsa.key");  // the tree's test key
    crypto::rsa::private_key key = crypto::rsa::private_key::from_pem(pem);
    crypto::rsa::public_key pub = key.public_key();

    auto sig = key.sign(crypto::hash_id::sha256, string("release 1.0").as_span());
    println("{}", pub.verify(crypto::hash_id::sha256, string("release 1.0").as_span(), sig));
    println("{}", pub.verify(crypto::hash_id::sha256, string("release 1.1").as_span(), sig));
    println("{}", pub.verify(crypto::hash_id::sha384, string("release 1.0").as_span(), sig));

    // the form of every verifying key: RS256, not PSS
    println("{}", pub.verify(string("release 1.0").as_span(), sig));
    println("{}",
            pub.verify(string("release 1.0").as_span(),
                       key.sign_pss(crypto::hash_id::sha256, string("release 1.0").as_span())));
}
```

Output:

```text
true
false
false
true
false
```

## See also

- [private_key::sign](../rsa-private_key/sign.md): makes the signature
- [verify_pss](verify_pss.md): the PSS signatures of a message
- [family::verifier](../family/verifier.md): what every verifying key's `verify` checks
- [verify_digest](verify_digest.md): the signature of a digest made by the program
- [sgcl::crypto::rsa::public_key](README.md)
