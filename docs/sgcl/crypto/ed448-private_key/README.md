[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md)

# sgcl::crypto::ed448::private_key

```cpp
#include <sgcl/crypto/ed448.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::ed448 {
    class private_key
    : public mixin::private_key<private_key> {
    public:
        using families = sgcl::families<family::private_key, family::signer>;
    };
}
```

`sgcl::crypto::ed448::private_key` is an Ed448 key that signs: a seed of 57 secret bytes, and what SHAKE256 of the
seed gives — the secret scalar, the prefix the nonces are derived from, and the
[public_key](../ed448-public_key/README.md) — all made once when the key is made. It signs messages with
[sign](sign.md), under an optional context, and digests of messages with [sign_prehashed](sign_prehashed.md),
deterministically: the same key, context and message give the same signature, and signing needs no random numbers. A
key is made by [generate](generate.md) from [random](../random/README.md), or read: from a seed (RFC 8032's private
key), from a PKCS #8 or a PEM.

It is a value that holds the seed, the scalar and the prefix in itself, 228 bytes with the public key, and zeroes
them when it goes; OpenSSL's `EVP_PKEY` is a pointer to a key on the heap.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A secret, so no copy.** The key is move-only: a second one is asked for by name with
  [clone](clone.md), a move leaves the key moved from zeroed, and the destructor zeroes the key
  with stores the compiler cannot drop ([secure_zero](../secure_zero.md)). What it gives out of its secret is a
  [secret\<57\>](../secret/README.md) or a [secret_bytes](../secret_bytes/README.md), which zero themselves in turn.
- **Where it lives.** On the stack or in a `unique_ptr`. In a managed object it stays in memory until the cycle
  that finds the object dead, and after it, since managed memory is not zeroed when an object dies.
- **A key moved from is no key.** Every operation on it but the assignment and the destructor throws `logic_error`,
  `clone` and `==` included, as on every key of the module.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](ed448-private_key.md) | takes another key over and zeroes it |
| `(destructor)` | zeroes the key |
| [operator=](operator_assign.md) | takes another key over and zeroes it |
| [clone](clone.md) | a second key of the same seed |

#### Making a key

| Function | Description |
|---|---|
| [generate](generate.md) | a new key from [random](../random/README.md) (static) |
| [from_seed](from_seed.md) | the key of a seed of 57 bytes (static) |
| [from_pkcs8_der](from_pkcs8_der.md) | the key of a PKCS #8 PrivateKeyInfo (static) |

#### Signatures

| Function | Description |
|---|---|
| [sign](sign.md) | the Ed448 signature of a message under a context, 114 bytes |
| [sign_prehashed](sign_prehashed.md) | the Ed448ph signature: of SHAKE256 of the message, 114 bytes |

#### Observers

| Function | Description |
|---|---|
| [public_key](public_key.md) | the public key, that verifies |
| [seed](seed.md) | the seed, as a secret |

#### Conversions

| Function | Description |
|---|---|
| [to_pkcs8_der](to_pkcs8_der.md) | the PKCS #8 PrivateKeyInfo, 73 bytes, as a secret |

#### From crypto::mixin::private_key

The PEM and sealed forms every private key with a PKCS #8 shares ([mixin::private_key](../mixin/private_key/README.md)), over the
class's own [to_pkcs8_der](to_pkcs8_der.md) and [from_pkcs8_der](from_pkcs8_der.md); a function over any member of
[family::private_key](../family/private_key.md) takes the key.

| Function | Description |
|---|---|
| [from_pem](../mixin/private_key/from_pem.md) | the key of PEM text, `PRIVATE KEY`, or encrypted under a password (static) |
| [from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md) | the key of an EncryptedPrivateKeyInfo under its password (static) |
| [to_pem](../mixin/private_key/to_pem.md) | the `PRIVATE KEY` block of PEM in a `secret_text`, or the key sealed under a password |
| [to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md) | the EncryptedPrivateKeyInfo of the key under a password |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two keys in constant time |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed448::private_key::generate();
    auto signature = key.sign(string("release 1.4.2").as_span());
    println("{} {}", signature.size(),
            key.public_key().verify(string("release 1.4.2").as_span(), signature));

    // the key kept for later, as PEM in a secret_text
    crypto::secret_text pem = key.to_pem();
    auto restored = crypto::ed448::private_key::from_pem(pem.as_span());
    println("{}", restored->sign(string("release 1.4.2").as_span()) == signature);
}
```

Output:

```text
114 true
true
```

## See also

- [ed448::public_key](../ed448-public_key/README.md): the key that verifies
- [read_secret](../read_secret.md): a key file read as a secret
- [family::private_key](../family/private_key.md): the private keys, and a function over any of them
- [family::signer](../family/signer.md): the keys that sign, and a function over any of them
- [sgcl::crypto::ed448](../ed448.md)
