[sgcl](../../README.md) › [crypto](../README.md) › [rsa](../rsa.md)

# sgcl::crypto::rsa::private_key

```cpp
#include <sgcl/crypto/rsa.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::rsa {
    using private_key = /* unspecified */;
    // a class: public mixin::private_key<private_key>, with
    // using families = sgcl::families<family::private_key, family::signer>;
}
```

`sgcl::crypto::rsa::private_key` is an RSA private key: its [public_key](../rsa-public_key/README.md) and the secret numbers d,
p, q, dP, dQ and qInv. It signs digests in PKCS #1 v1.5 and in PSS and decrypts what OAEP encrypted for it. A key is
made by [generate](generate.md), or read from PKCS #1, PKCS #8 or PEM, checked whole when it is read.

Go's `rsa.PrivateKey` is a struct whose numbers are `big.Int`s any code may read, copy and change, kept in memory
that nothing zeroes. Here the numbers are in one block of words of the key's own, out of the managed heap, never
given out but as an encoding in a [secret_bytes](../secret_bytes/README.md), and zeroed when the key goes.

## Rules

- **Move-only.** A copy of a secret is made by name, [clone](clone.md); a move leaves the source
  empty, and every call on an empty key but the assignment is `logic_error`, `bits` and `size` included. Keep a key
  on the stack or in a `unique_ptr`: it holds no `tracked_ptr` and may live anywhere, its numbers in memory of its
  own.
- **Zeroed when it goes.** The block of the numbers, and every word of scratch an operation uses, is zeroed with
  stores the compiler cannot drop. [to_pkcs1_der](to_pkcs1_der.md) and
  [to_pkcs8_der](to_pkcs8_der.md) give the secret in a [secret_bytes](../secret_bytes/README.md),
  [to_pem](../mixin/private_key/to_pem.md) in a [secret_text](../secret_text/README.md); what [decrypt_oaep](decrypt_oaep.md) returns is the user's data,
  a `vector<byte>`, and a key unwrapped goes to [decrypt_oaep_to](decrypt_oaep_to.md) instead.
- **Constant time** for every secret, **blinded**, and **checked** with the public exponent before a result leaves
  ([The rules](../rsa.md#rules) of rsa).
- **Reading keys never throws**: a key that cannot be read is an [expected](../../core/expected/README.md) with a
  [crypto::error](../error/README.md). Signing throws for the program's own mistakes: a digest of another length than its
  hash's, an unknown [hash_id](../hash_id.md).
- **Reading from many threads at once is safe**: no member changes the key but the assignment; each operation draws
  its own blinding.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](rsa-private_key.md) | moves a key; a copy is deleted |
| `(destructor)` | zeroes the numbers and frees them |
| [operator=](operator_assign.md) | moves another key in |

#### Making and reading

| Function | Description |
|---|---|
| [generate](generate.md) | a new key of a number of bits (static) |
| [from_pkcs1_der](from_pkcs1_der.md) | a key from PKCS #1's RSAPrivateKey (static) |
| [from_pkcs8_der](from_pkcs8_der.md) | a key from a PKCS #8 PrivateKeyInfo (static) |
| [clone](clone.md) | a second key with the same numbers |

#### Observers

| Function | Description |
|---|---|
| [public_key](public_key.md) | the public key |
| [bits](bits.md) | the modulus's bits |
| [size](size.md) | the modulus's bytes: the length of a signature |

#### Signing

| Function | Description |
|---|---|
| [sign](sign.md) | the PKCS #1 v1.5 signature of a message, hashed inside, SHA-256 (RS256) by default |
| [sign_pss](sign_pss.md) | a PSS signature of a message, hashed inside |
| [sign_digest](sign_digest.md) | the PKCS #1 v1.5 signature of a digest |
| [sign_digest_pss](sign_digest_pss.md) | a PSS signature of a digest |

#### Decryption

| Function | Description |
|---|---|
| [decrypt_oaep](decrypt_oaep.md) | the message of an OAEP ciphertext |
| [decrypt_oaep_to](decrypt_oaep_to.md) | the message into the program's buffer |

#### Encoding

| Function | Description |
|---|---|
| [to_pkcs1_der](to_pkcs1_der.md) | PKCS #1's RSAPrivateKey |
| [to_pkcs8_der](to_pkcs8_der.md) | the PKCS #8 PrivateKeyInfo |

#### From crypto::mixin::private_key

The PEM and sealed forms every private key with a PKCS #8 shares ([mixin::private_key](../mixin/private_key/README.md)), over the
class's own [to_pkcs8_der](to_pkcs8_der.md) and [from_pkcs8_der](from_pkcs8_der.md); a function over any member of
[family::private_key](../family/private_key.md) takes the key.

| Function | Description |
|---|---|
| [from_pem](../mixin/private_key/from_pem.md) | the key of PEM text, `PRIVATE KEY` or `RSA PRIVATE KEY`, or encrypted under a password (static) |
| [from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md) | the key of an EncryptedPrivateKeyInfo under its password (static) |
| [to_pem](../mixin/private_key/to_pem.md) | the `PRIVATE KEY` block of PEM in a `secret_text`, or the key sealed under a password |
| [to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md) | the EncryptedPrivateKeyInfo of the key under a password |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a key file: its bytes straight into a secret_bytes
    auto pem = crypto::read_secret("tests/net/tls_testdata/rsa.key");
    auto key = crypto::rsa::private_key::from_pem(pem);
    if (!key) {
        eprintln(key.error().message());
        return 1;
    }
    println("{} bits", key->bits());

    auto digest = crypto::sha256::of("release 1.0");
    auto sig = key->sign_digest(crypto::hash_id::sha256, digest);
    println("{}", key->public_key().verify_digest(crypto::hash_id::sha256, digest, sig));
}
```

Output:

```text
2048 bits
true
```

## See also

- [public_key](../rsa-public_key/README.md): what verifies and encrypts
- [read_secret](../read_secret.md): a key file read without passing through managed memory
- [secret_bytes](../secret_bytes/README.md): what the encodings of a key are
- [family::private_key](../family/private_key.md): the private keys, and a function over any of them
- [family::signer](../family/signer.md): the keys that sign, and a function over any of them
- [sgcl::crypto::rsa](../rsa.md)
