[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::signer

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct signer;  // sign(span<const byte>) const
}
```

The family of the keys that sign: whatever signs a message with a key it holds, chooses the hash itself, and
declares the family in one line. Its members are the signing private keys of the module —
[ed25519](../ed25519-private_key/README.md), [ed448](../ed448-private_key/README.md), ECDSA on [P-256, P-384 and
P-521](../p256-private_key/README.md), [rsa](../rsa-private_key/README.md), the three [ML-DSA
sets](../mldsa65-private_key/README.md) and the twelve [SLH-DSA sets](../slhdsa_sha2_128s-private_key/README.md) — a
key on a PKCS #11 token, [pkcs11::private_key](../pkcs11-private_key/README.md), and
[net::ssh::private_key](../../net/ssh/private_key/README.md). It is Go's `crypto.Signer`, asked for statically: the
key chooses its hash, nothing is passed for it. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::signer> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `sign(message)` | `sign(span<const byte>) const`, the message's bytes, a text through its `as_span()` | the signature of the message, in the kind's own form (below): bytes, or an `expected` of them where the key can fail | required | the kind's, on its page |

The contract asks for no `noexcept` and for no type of the result: each kind gives its signature in its own form.

What `sign(message)` signs with, by the member:

| Key | `sign(message)` |
|---|---|
| Ed25519, Ed448 | pure EdDSA (RFC 8032), the message itself, Ed448 with the empty context; an `array<byte, 64>` or an `array<byte, 114>` |
| ECDSA on P-256, P-384, P-521 | the message's SHA-256, SHA-384 or SHA-512, the curve's own as TLS 1.3 and JWS pair them, signed hedged; an ECDSA-Sig-Value in DER, a `vector<byte>` |
| RSA | PKCS #1 v1.5 with SHA-256, RS256, deterministic; a `vector<byte>` |
| ML-DSA, SLH-DSA | the message with the empty context, hedged; a `vector<byte>` |
| net::ssh::private_key | the key's own algorithm (`ssh-ed25519`, `ecdsa-sha2-nistp256` …, `rsa-sha2-512`), the signature blob of RFC 4253 §6.6 |
| pkcs11::private_key | as the module's key of its kind signs, the token signing; an `expected<vector<byte>, error>`, the token's error (removed, closed, a device error) its error |

The other forms stay each kind's own and outside the family: RSA's `hash_id` and PSS forms, ECDSA's digest forms,
Ed448's and ML-DSA's contexts and options.

## Implications

`signer` implies nothing and is implied by nothing. A signer need not be a [private_key](private_key.md) of the
family: a key on a token has no PKCS #8 and no `generate`, and its public half is an
[x509::public_key](../x509-public_key/README.md), which is no [verifier](verifier.md). A function that checks what
it signed asks for both families.

## Provider

None. Each kind signs in a way of its own, and they share the shape of a call, not a body.

## Value

None. None is planned for the protocols either: a signature through a table would cost nothing beside the signature
itself (Ed25519 10.3 µs, ECDSA on P-256 20.4 µs, a static call or not). But the protocols of the library that sign —
TLS, X.509, JOSE, COSE, DKIM, SSH, ACME — write the identifier of the algorithm and check the key against a
certificate or a JWK, so they need the key's kind: each takes the kinds it knows, a closed list
([x509::signing_key](../x509-signing_key/README.md) holds those kinds and the key on a token), and nothing in the
library keeps a signer whose kind it does not know. A signer of the program's own — a key in a KMS or an HSM of its
own — joining TLS and X.509 needs more than `sign`: the algorithm and the public half, a contract of its own. A
value of the family comes with the first function of the library that keeps "any signer" past a call; the members do
not change for it.

## The form of a function

- A function over any signing key takes the full class, `const req::declares<crypto::family::signer> auto& key`,
  and calls `key.sign(message)`: the class's own member runs, a static call, and nothing is made at the call. The
  result is taken with `auto`, since its type is the kind's.
- A function that checks what it signed asks for the public half too, a conjunction:
  `requires req::declares<K, crypto::family::signer> && req::declares<K, crypto::family::private_key>`, and calls
  `key.public_key().verify(message, signature)`.
- A function of a protocol takes the same form and names the kinds it signs with in its own `requires`:
  [tls::identity::from_key](../../net/tls/identity/from_key.md),
  [dkim::signer::from_key](../../net/dkim/signer/from_key.md),
  [ssh::private_key::from_key](../../net/ssh/private_key/from_key.md),
  [acme::account_key::from_key](../../net/acme/account_key/from_key.md), [cose::sign1](../cose-sign1.md) and
  [x509::signing_key](../x509-signing_key/x509-signing_key.md). A member of the family outside the list, the
  library's or the program's, does not compile there.
- A test checks membership with `static_assert(req::declares<T, crypto::family::signer>)`, and its negation for a
  type outside the family: a key that only agrees ([x25519::private_key](../x25519-private_key/README.md)), a class
  of the program with `sign` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::signer>;`, and a `const` `sign` of a
message; every function of the form above takes it then, but those of the protocols, whose lists name the library's
kinds.

## Satisfied by

- the private keys of [ed25519](../ed25519-private_key/README.md), [ed448](../ed448-private_key/README.md) and
  [rsa](../rsa-private_key/README.md);
- [p256::private_key](../p256-private_key/README.md) and those of [p384](../p384.md) and [p521](../p521.md);
- the private keys of the ML-DSA sets ([mldsa65](../mldsa65-private_key/README.md)) and of the twelve SLH-DSA sets
  ([slhdsa_sha2_128s](../slhdsa_sha2_128s-private_key/README.md) … `slhdsa_shake_256f`);
- [pkcs11::private_key](../pkcs11-private_key/README.md) and [net::ssh::private_key](../../net/ssh/private_key/README.md);
- a class with the line and `sign`.

Not by a key that only agrees ([x25519](../x25519-private_key/README.md), [x448](../x448-private_key/README.md),
[ecdh_key](../p256-ecdh_key/README.md)), by [hpke::private_key](../hpke-private_key/README.md), by a public key,
nor by a class with `sign` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any signing key: the signature of a note in base64, as a release's signature file keeps it
string signature_of(const req::declares<crypto::family::signer> auto& key, const string& note) {
    return encoding::base64::standard.encode(key.sign(note.as_span()));
}

int main() {
    auto key = crypto::ed25519::private_key::from_seed(encoding::hex::decode(
        "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"));
    println("{}", signature_of(*key, "release 1.4.2"));
    println("{} {} {}", req::declares<crypto::rsa::private_key, crypto::family::signer>,
            req::declares<crypto::pkcs11::private_key, crypto::family::signer>,
            req::declares<crypto::x448::private_key, crypto::family::signer>);
}
```

Output:

```text
xD9iLSuVtifcCNdzDMaglXmQgPtaKDPQph0ZcdFG+mUxbdMZa07OL9sr2B0D8E9ZAJ4h+tX4Jat9hmS500tPDg==
true true false
```

A key that signs and has a public half, two families of one object; and a signer of the program, which the
function over any signer takes:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// A signer of the program: a key it keeps elsewhere, here an Ed25519 key it holds
struct remote_signer {
    using families = sgcl::families<crypto::family::signer>;
    array<byte, 64> sign(span<const byte> message) const { return key.sign(message); }
    crypto::ed25519::private_key key = crypto::ed25519::private_key::generate();
};

// Any signing key: the length of a signature
size_t signature_length(const req::declares<crypto::family::signer> auto& key) {
    auto signature = key.sign(string("release 1.4.2").as_span());
    return signature.size();
}

// A key that signs and has a public half: the signature checked by it
template<class K>
requires req::declares<K, crypto::family::signer> && req::declares<K, crypto::family::private_key>
bool signs_and_verifies(const K& key, const string& message) {
    auto signature = key.sign(message.as_span());
    return key.public_key().verify(message.as_span(), signature);
}

int main() {
    println("{} {}", signature_length(remote_signer()),
            signature_length(crypto::p256::private_key::generate()) <= 72);
    println("{} {} {}", signs_and_verifies(crypto::ed25519::private_key::generate(), "release 1.4.2"),
            signs_and_verifies(crypto::p256::private_key::generate(), "release 1.4.2"),
            signs_and_verifies(crypto::mldsa44::private_key::generate(), "release 1.4.2"));
}
```

Output:

```text
64 true
true true true
```

## See also

- [The families of crypto](README.md)
- [verifier](verifier.md): the keys that check what these sign
- [private_key](private_key.md): the family of the private keys, signing or not
- [x509::signing_key](../x509-signing_key/README.md): the kinds X.509 signs with, and a key on a token
- [req::declares](../../core/req/declares.md)
