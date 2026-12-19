[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::private_key

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct private_key;  // movable; public_key() const, its public half
}
```

The family of the private keys: whatever holds the secret half of a key pair in itself, moves rather than copies,
gives its public half, and declares the family in one line. Its members are the private keys of
[ed25519](../ed25519-private_key/README.md), [ed448](../ed448-private_key/README.md),
[x25519](../x25519-private_key/README.md), [x448](../x448-private_key/README.md),
[hpke](../hpke-private_key/README.md) and [rsa](../rsa-private_key/README.md), the ECDSA and the ECDH keys of
[P-256](../p256-private_key/README.md), [P-384 and P-521](../p256-ecdh_key/README.md), and the private keys of the
three [ML-DSA sets](../mldsa65-private_key/README.md) and the twelve [SLH-DSA
sets](../slhdsa_sha2_128s-private_key/README.md): 27 classes. Each keeps its secret in the object, zeroes it when it
goes, and is copied only by name with `clone`. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::private_key> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| move | `std::movable`: the move constructor and the move assignment | the key taken over; every member of the library zeroes what it moved from and has no copy | required | constant, or the size of the key held in the object |
| `public_key()` | `public_key() const`, a class | the key's public half: every member of the library gives a member of [public_key](public_key.md) of its own kind | required | the member's: constant where the key keeps its half, a scalar multiplication or a hash where it computes it |

The contract asks for no `noexcept`.

`generate`, `clone`, `==` in constant time and the reading and writing of each kind (a seed, PKCS #8, SEC 1,
PKCS #1) are each class's own, with the arguments of its kind (RSA's bits, HPKE's KEM), and outside the family. The
PEM and sealed forms of the keys with a PKCS #8 form are the provider's.

## Implications

`private_key` implies nothing and is implied by nothing. A private key need not sign
([x25519](../x25519-private_key/README.md) agrees, [hpke](../hpke-private_key/README.md) opens), and a signer need
not be a private key of the family ([pkcs11::private_key](../pkcs11-private_key/README.md) stays on its token, with
no PKCS #8 and no `generate`): a function that needs both asks for both, [signer](signer.md) and `private_key`.

## Provider

[mixin::private_key\<D\>](../mixin/private_key/README.md) gives a member with a PKCS #8 form, over the class's own
`to_pkcs8_der()` and `from_pkcs8_der(der)`, the forms that read and write the key as PEM and under a password:
[from_pem](../mixin/private_key/from_pem.md), [from_pkcs8_der](../mixin/private_key/from_pkcs8_der.md) of an
EncryptedPrivateKeyInfo, [to_pem](../mixin/private_key/to_pem.md) and
[to_pkcs8_der](../mixin/private_key/to_pkcs8_der.md) under a password. Every member derives it; the keys of ML-DSA,
SLH-DSA and HPKE have no PKCS #8 form here and get none of its forms. It looks at no family and declares nothing.

## Value

None. Nothing in the library keeps a private key whose kind it does not know, and a key is move-only, held where its
secret is safe ([the rules of crypto](../README.md#the-rules)).

## The form of a function

- A function over any private key takes the full class,
  `const req::declares<crypto::family::private_key> auto& key`, and calls `key.public_key()`: the class's own member
  runs, a static call, and nothing is made at the call. A function that takes the key over, a sink, takes it by
  value, `req::declares<crypto::family::private_key> auto key`, and the caller moves it in;
  [age::identity](../age-identity/age-identity.md) and [jose::jwk](../jose-jwk/jose-jwk.md) do, for the kinds they
  know.
- A function that makes a key of any kind takes the class as a template parameter,
  `template<class K> requires req::declares<K, crypto::family::private_key>`, and calls the class's own
  `K::generate()`; one that writes a key file asks for the provider's forms in its own `requires`.
- A test checks membership with `static_assert(req::declares<T, crypto::family::private_key>)`, and its negation
  for a type outside the family: a public key, an ML-KEM
  [decapsulation_key](../mlkem768-decapsulation_key/README.md), [pkcs11::private_key](../pkcs11-private_key/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::private_key>;`, a move, and a `const`
`public_key()`; every function of the form above takes it then, but a protocol's with a closed list. It derives
[mixin::private_key](../mixin/private_key/README.md) for the PEM forms where it has `to_pkcs8_der()` and
`from_pkcs8_der(der)` of its own.

## Satisfied by

- the private keys of [ed25519](../ed25519-private_key/README.md), [ed448](../ed448-private_key/README.md),
  [x25519](../x25519-private_key/README.md), [x448](../x448-private_key/README.md), [rsa](../rsa-private_key/README.md)
  and [hpke](../hpke-private_key/README.md);
- [p256::private_key](../p256-private_key/README.md), [p256::ecdh_key](../p256-ecdh_key/README.md) and those of
  [p384](../p384.md) and [p521](../p521.md);
- the private keys of the ML-DSA sets [mldsa44, mldsa65 and mldsa87](../mldsa65-private_key/README.md) and of the
  twelve SLH-DSA sets ([slhdsa_sha2_128s](../slhdsa_sha2_128s-private_key/README.md) … `slhdsa_shake_256f`);
- a class with the line, a move and `public_key()`.

Not by a public key, by an ML-KEM [decapsulation_key](../mlkem768-decapsulation_key/README.md) (the family
[decapsulator](decapsulator.md)), by [pkcs11::private_key](../pkcs11-private_key/README.md), which stays on its
token, nor by a class with a `public_key()` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any private key: only its public half is given out
auto publish(const req::declares<crypto::family::private_key> auto& key) {
    return key.public_key();
}

int main() {
    auto alice = crypto::x25519::private_key::generate();
    auto signer = crypto::mldsa44::private_key::generate();
    println("{} {}", publish(alice) == alice.public_key(), publish(signer) == signer.public_key());
    println("{} {} {}", req::declares<crypto::p521::ecdh_key, crypto::family::private_key>,
            req::declares<crypto::mlkem768::decapsulation_key, crypto::family::private_key>,
            req::declares<crypto::x25519::public_key, crypto::family::private_key>);
}
```

Output:

```text
true true
true false false
```

## See also

- [The families of crypto](README.md)
- [mixin::private_key](../mixin/private_key/README.md): the provider, the PEM and sealed forms
- [public_key](public_key.md): the public halves
- [signer](signer.md), [key_agreement](key_agreement.md): the private keys that sign, and that agree
- [req::declares](../../core/req/declares.md)
