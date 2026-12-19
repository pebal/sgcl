[sgcl](../../README.md) › [crypto](../README.md) › family

# sgcl::crypto::family

```cpp
#include <sgcl/crypto/family.h>   // namespace sgcl::crypto::family; or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct private_key;     // movable; public_key() const, its public half
    struct public_key;      // copyable; ==
    struct signer;          // sign(message) const
    struct verifier;        // verify(message, signature) const -> bool
    struct key_agreement;   // shared_secret(peer) const -> expected
    struct aead;            // seal(nonce, plaintext[, aad]), open(nonce, sealed[, aad]), seal_to, open_to
    struct stream_cipher;   // xor_key_stream(out, in), seek(n)
    struct encapsulator;    // static from_bytes(bytes), bytes(), encapsulate()
    struct decapsulator;    // static generate(), static from_seed(seed), seed(), encapsulation_key(),
                            // decapsulate(ciphertext)
}
```

The families of crypto say which classes of the module do the same thing with keys of different kinds: the
private keys and their public halves, the keys that sign and those that verify, the keys of a key agreement, the
authenticated ciphers, the stream ciphers, and the two halves of a KEM. A **family** is a declaration and a
contract, never a base class ([the families of core](../../core/family/README.md)): its tag is an empty type in
`sgcl::crypto::family`, and a class says which families it belongs to in one line in its body:

`using families = sgcl::families<crypto::family::private_key, crypto::family::signer>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. No family implies another: a
private key need not sign ([x25519](../x25519-private_key/README.md) agrees on a secret), a signer need not be a private
key of the family ([pkcs11::private_key](../pkcs11-private_key/README.md) stays on its token), a verifier need not be a
public key ([cose::key](../cose-key/README.md)), and a public key need not verify
([x25519::public_key](../x25519-public_key/README.md)). None has a value: the nine are **static**. A key is made, read
and written once per key, a signature, an agreement or an encapsulation is made once per message or handshake, and an
AEAD or a stream cipher is called once per record, so a function over any member takes the full class and calls the
contract's members by name; the class's own method is the one that runs, a static call, and nothing is made at the call.

A **provider**, `mixin::<name><D>` ([the mixins of crypto](../mixin/README.md)), is where a family's shared code
lives: [mixin::private_key](../mixin/private_key/README.md) gives the private keys with a PKCS #8 form their PEM
and sealed forms over the class's own PKCS #8, and [mixin::aead](../mixin/aead/README.md) gives every AEAD its
`seal`, `open`, `seal_to` and `open_to` over the class's two operations on raw bytes. A class derives the provider
it wants and keeps the line that declares its families; a provider declares nothing. The other seven families have
no provider: their members share the shape of a call and not a body.

## The rules

- **One line declares.** A class lists every family of crypto it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout (a key on a token stays one
  word), and costs nothing at run time.
- **The static form.** A function over any member takes the full class:
  `const req::declares<crypto::family::signer> auto&` to sign, and the same for the other families; a stream
  cipher by `req::declares<crypto::family::stream_cipher> auto&`, since its keystream moves on with every call; a
  key by value where the function takes it over, since a private key is move-only; and a template parameter,
  `template<class K> requires req::declares<K, crypto::family::decapsulator>`, where it calls the static forms,
  `K::generate()`, `K::from_seed(seed)`, `K::from_bytes(bytes)`.
- **Two families of one object** are asked for together:
  `requires req::declares<K, crypto::family::signer> && req::declares<K, crypto::family::private_key>` takes a key
  that signs and has a public half to check its signatures with.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call, and the line and the
  contract cost nothing at run time.
- **No value.** Nothing in the library keeps a key, a signer or a cipher whose type it does not know. The protocols
  that sign — TLS, X.509, JOSE, COSE, DKIM, SSH, ACME — write the name of the algorithm and check the key against a
  certificate or a JWK, so they take the kinds they know ([signer](signer.md)).
- **A closed list.** A function of a protocol takes a family's form and names the kinds it knows in its own
  `requires`: [tls::identity::from_key](../../net/tls/identity/from_key.md) takes the signing keys TLS 1.3 signs
  with and a key on a token. A member of the family outside the list, the library's or the program's, does not
  compile there.
- **A class of the program.** A class joins a family by the line and the contract's members; every function of the
  form above takes it then as it takes the library's, but a function with a closed list. A type the program cannot
  change joins through one specialization of `sgcl::family_traits<T>` with its `families` line.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. The keys of
  the ML-KEM, ML-DSA and SLH-DSA sets are `final`.
- **A test** checks membership with `static_assert(req::declares<T, crypto::family::signer>)`, and its negation for
  a type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of crypto, each with its page: the contract as a table, the provider, the members, and the form a
function and a test take.

| Family | Header | Description |
|---|---|---|
| [aead](aead.md) | `family.h` | a cipher that seals and opens with a tag: the seven AEADs; the provider `mixin::aead` |
| [decapsulator](decapsulator.md) | `family.h` | the secret half of a KEM: the decapsulation keys of the three ML-KEM sets |
| [encapsulator](encapsulator.md) | `family.h` | the public half of a KEM: the encapsulation keys of the three ML-KEM sets |
| [key_agreement](key_agreement.md) | `family.h` | a key that agrees on a secret with a peer's public key: X25519, X448, ECDH on the NIST curves |
| [private_key](private_key.md) | `family.h` | a private key with its public half: 27 classes; the provider `mixin::private_key` |
| [public_key](public_key.md) | `family.h` | a public key, a value copied and compared: 24 classes |
| [signer](signer.md) | `family.h` | a key that signs a message: 23 classes, a key on a token and SSH's among them |
| [stream_cipher](stream_cipher.md) | `family.h` | a keystream XORed into the data: `aes_ctr`, `chacha20` |
| [verifier](verifier.md) | `family.h` | a key that checks a signature: 23 classes, COSE's and SSH's among them |

## What each class declares

| Class | Declares |
|---|---|
| [aes_ccm](../aes_ccm/README.md), [aes_gcm](../aes_gcm/README.md), [aes_gcm_siv](../aes_gcm_siv/README.md), [aes_ocb](../aes_ocb/README.md), [aes_siv](../aes_siv/README.md), [chacha20_poly1305](../chacha20_poly1305/README.md), [xchacha20_poly1305](../xchacha20_poly1305/README.md) | `aead` |
| [aes_ctr](../aes_ctr/README.md), [chacha20](../chacha20/README.md) | `stream_cipher` |
| [cose::key](../cose-key/README.md) | `verifier` |
| [ed25519::private_key](../ed25519-private_key/README.md), [ed448::private_key](../ed448-private_key/README.md) | `private_key`, `signer` |
| [ed25519::public_key](../ed25519-public_key/README.md), [ed448::public_key](../ed448-public_key/README.md) | `public_key`, `verifier` |
| [hpke::private_key](../hpke-private_key/README.md) | `private_key` |
| [hpke::public_key](../hpke-public_key/README.md), [x25519::public_key](../x25519-public_key/README.md), [x448::public_key](../x448-public_key/README.md) | `public_key` |
| [mldsa44, mldsa65, mldsa87::private_key](../mldsa65-private_key/README.md), the twelve [SLH-DSA sets' private_key](../slhdsa_sha2_128s-private_key/README.md) | `private_key`, `signer` |
| [mldsa44, mldsa65, mldsa87::public_key](../mldsa65-public_key/README.md), the twelve [SLH-DSA sets' public_key](../slhdsa_sha2_128s-public_key/README.md) | `public_key`, `verifier` |
| [mlkem512, mlkem768, mlkem1024::decapsulation_key](../mlkem768-decapsulation_key/README.md) | `decapsulator` |
| [mlkem512, mlkem768, mlkem1024::encapsulation_key](../mlkem768-encapsulation_key/README.md) | `encapsulator` |
| [net::ssh::private_key](../../net/ssh/private_key/README.md), [pkcs11::private_key](../pkcs11-private_key/README.md) | `signer` |
| [net::ssh::public_key](../../net/ssh/public_key/README.md) | `verifier` |
| [p256, p384, p521::ecdh_key](../p256-ecdh_key/README.md), [x25519::private_key](../x25519-private_key/README.md), [x448::private_key](../x448-private_key/README.md) | `key_agreement`, `private_key` |
| [p256, p384, p521::private_key](../p256-private_key/README.md), [rsa::private_key](../rsa-private_key/README.md) | `private_key`, `signer` |
| [p256, p384, p521::public_key](../p256-public_key/README.md), [rsa::public_key](../rsa-public_key/README.md) | `public_key`, `verifier` |

[crypto::error](../error/README.md) declares [sgcl::family::error](../../core/family/error.md), the family of the
library's errors; age's [writer](../age-writer/README.md) and [reader](../age-reader/README.md) declare io's
families of the streams ([the families of io](../../io/family/README.md)); the digests of the module declare
[hash::family::hasher](../../hash/family/hasher.md).

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of crypto](../mixin/README.md): the providers
- [the families of hash](../../hash/family/README.md): the digests of crypto among the hashers
- `tests/crypto/families.cpp`: every member, the families both ways, every operation through the family's form
