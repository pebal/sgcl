[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::public_key

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct public_key;  // copyable; ==
}
```

The family of the public keys: whatever is the public half of a key pair, a value copied freely and compared with
`==`, what a private key's `public_key()` gives, and declares the family in one line. Its members are the public
keys of [ed25519](../ed25519-public_key/README.md), [ed448](../ed448-public_key/README.md),
[x25519](../x25519-public_key/README.md), [x448](../x448-public_key/README.md),
[hpke](../hpke-public_key/README.md), [rsa](../rsa-public_key/README.md), of [P-256, P-384 and
P-521](../p256-public_key/README.md), and of the three [ML-DSA sets](../mldsa65-public_key/README.md) and the twelve
[SLH-DSA sets](../slhdsa_sha2_128s-public_key/README.md): 24 classes, the halves of the 27 [private
keys](private_key.md) (the ECDSA and the ECDH key of a curve share theirs). The family is static: a function over it
takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::public_key> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| copy | `std::copyable`: the copy and the move, constructors and assignments | a second value of the same key | required | the size of the key |
| `==`, `!=` | `std::equality_comparable` | whether two keys are the same key: the same bytes | required | linear in the key's bytes |

The contract asks for no `noexcept`.

The reading and writing of each kind are its own and outside the family, since each has the encodings its standards
give it: `from_bytes(bytes)` and `bytes()` for a key with a raw form (RSA's is PKCS #1, `from_pkcs1_der` and
`to_pkcs1_der`; HPKE's names its KEM, `from_bytes(kem, bytes)`), and `from_pkix_der(der)` and `to_pkix_der()` for a
key with a SubjectPublicKeyInfo, all but ML-DSA, SLH-DSA and HPKE.

## Implications

`public_key` implies nothing and is implied by nothing. The public keys of the signing keys are also
[verifier](verifier.md)s; those of X25519, X448 and the NIST curves are the peers of a
[key_agreement](key_agreement.md). A verifier need not be a public key of the family:
[cose::key](../cose-key/README.md) and [net::ssh::public_key](../../net/ssh/public_key/README.md) are not.

## Provider

None. Each kind reads and writes its own encodings, and they share no body.

## Value

None. The members are values already, and nothing in the library keeps a public key whose kind it does not know.

## The form of a function

- A function over any public key takes the full class, `const req::declares<crypto::family::public_key> auto& key`,
  and copies or compares it: the class's own members run, a static call, and nothing is made at the call. A
  function of a format takes the same form and names the kinds the format knows in its own `requires`:
  [jose::jwk](../jose-jwk/jose-jwk.md), [age::recipient](../age-recipient/age-recipient.md) and
  [pkcs11::private_key::derive](../pkcs11-private_key/derive.md) do.
- A test checks membership with `static_assert(req::declares<T, crypto::family::public_key>)`, and its negation for
  a type outside the family: a private key, [x509::public_key](../x509-public_key/README.md),
  [cose::key](../cose-key/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::public_key>;`, a copy and `==`; every
function of the form above takes it then, but a format's with a closed list.

## Satisfied by

- the public keys of [ed25519](../ed25519-public_key/README.md), [ed448](../ed448-public_key/README.md),
  [x25519](../x25519-public_key/README.md), [x448](../x448-public_key/README.md), [rsa](../rsa-public_key/README.md),
  [p256](../p256-public_key/README.md), [p384](../p384.md) and [p521](../p521.md);
- the public keys of the ML-DSA sets [mldsa44, mldsa65 and mldsa87](../mldsa65-public_key/README.md), of the twelve
  SLH-DSA sets ([slhdsa_sha2_128s](../slhdsa_sha2_128s-public_key/README.md) … `slhdsa_shake_256f`), and
  [hpke::public_key](../hpke-public_key/README.md);
- a class with the line, a copy and `==`.

Not by a private key, by an ML-KEM [encapsulation_key](../mlkem768-encapsulation_key/README.md) (the family
[encapsulator](encapsulator.md)), by [x509::public_key](../x509-public_key/README.md) (a certificate's key of any
kind, read from its DER), by [cose::key](../cose-key/README.md) and
[net::ssh::public_key](../../net/ssh/public_key/README.md), which are [verifier](verifier.md)s, nor by a class with
`==` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any public key: whether it is one of the keys a program trusts
template<class K> requires req::declares<K, crypto::family::public_key>
bool trusted(const K& key, const vector<K>& trusted_keys) {
    for (const auto& k : trusted_keys) {
        if (k == key) {
            return true;
        }
    }
    return false;
}

int main() {
    auto peer = crypto::x25519::private_key::from_bytes(encoding::hex::decode(
        "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a"));
    vector<crypto::x25519::public_key> keys = {peer->public_key()};
    println("{} {}", trusted(peer->public_key(), keys),
            trusted(crypto::x25519::private_key::generate().public_key(), keys));
    println("{} {}", req::declares<crypto::mldsa87::public_key, crypto::family::public_key>,
            req::declares<crypto::cose::key, crypto::family::public_key>);
}
```

Output:

```text
true false
true false
```

## See also

- [The families of crypto](README.md)
- [private_key](private_key.md): the private halves
- [verifier](verifier.md): the keys that check signatures
- [key_agreement](key_agreement.md): the keys whose peers the public keys of X25519, X448 and the NIST curves are
- [req::declares](../../core/req/declares.md)
