[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::verifier

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct verifier;  // verify(span<const byte>, span<const byte>) const -> bool
}
```

The family of the keys that check signatures: whatever says whether a signature is its key's over a message, with
the hash its kind chooses, and declares the family in one line. Its members are the public halves of the signing
keys — [ed25519](../ed25519-public_key/README.md), [ed448](../ed448-public_key/README.md), ECDSA on [P-256, P-384
and P-521](../p256-public_key/README.md), [rsa](../rsa-public_key/README.md), the three [ML-DSA
sets](../mldsa65-public_key/README.md) and the twelve [SLH-DSA sets](../slhdsa_sha2_128s-public_key/README.md) —
[cose::key](../cose-key/README.md), which checks COSE's form under its algorithm, and
[net::ssh::public_key](../../net/ssh/public_key/README.md), which checks an SSH signature blob. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::verifier> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `verify(message, signature)` | `verify(span<const byte>, span<const byte>) const`, exactly `bool` | whether the signature is the key's over the message; `false`, never an exception, for one of another length, form, key or message | required | the kind's, on its page |

The contract asks for no `noexcept`; every member declares `verify` `[[nodiscard]]`, since a dropped result of a
verification is a hole.

The signature is in the form its signer's `sign(message)` gives ([signer](signer.md)): 64 or 114 bytes of EdDSA, an
ECDSA-Sig-Value in DER over the curve's hash, PKCS #1 v1.5 with SHA-256 for RSA (a PSS signature is `false`:
[verify_pss](../rsa-public_key/verify_pss.md) checks it), the signature blob of SSH; [cose::key](../cose-key/verify.md)
checks COSE's form under the key's algorithm, r ‖ s for ECDSA, RS256 or PS256 for RSA. The other forms stay each
kind's own: RSA's `hash_id` and PSS forms, ECDSA's digest forms, Ed448's and ML-DSA's contexts and options.

## Implications

`verifier` implies nothing and is implied by nothing. A verifier need not be a [public_key](public_key.md) of the
family ([cose::key](../cose-key/README.md) and [net::ssh::public_key](../../net/ssh/public_key/README.md) are not),
and a public key need not verify ([x25519::public_key](../x25519-public_key/README.md)).

## Provider

None. Each kind verifies in a way of its own.

## Value

None. Nothing in the library keeps a verifying key whose kind it does not know; a protocol checks the kind against
the algorithm it reads. [cose::key](../cose-key/cose-key.md) takes the kinds COSE verifies with.

## The form of a function

- A function over any verifying key takes the full class,
  `const req::declares<crypto::family::verifier> auto& key`, and calls `key.verify(message, signature)`: the class's
  own member runs, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, crypto::family::verifier>)`, and its negation for
  a type outside the family: the public key of a key agreement, [x509::public_key](../x509-public_key/README.md), a
  class of the program with `verify` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::verifier>;`, and a `const` `verify` of a
message and a signature that gives a `bool`; every function of the form above takes it then, but a protocol's with a
closed list.

## Satisfied by

- the public keys of [ed25519](../ed25519-public_key/README.md), [ed448](../ed448-public_key/README.md),
  [rsa](../rsa-public_key/README.md), [p256](../p256-public_key/README.md), [p384](../p384.md) and [p521](../p521.md);
- the public keys of the ML-DSA sets ([mldsa65](../mldsa65-public_key/README.md)) and of the twelve SLH-DSA sets
  ([slhdsa_sha2_128s](../slhdsa_sha2_128s-public_key/README.md) … `slhdsa_shake_256f`);
- [cose::key](../cose-key/README.md) and [net::ssh::public_key](../../net/ssh/public_key/README.md);
- a class with the line and `verify`.

Not by the public keys of a key agreement ([x25519](../x25519-public_key/README.md),
[x448](../x448-public_key/README.md)) or of [HPKE](../hpke-public_key/README.md), by
[x509::public_key](../x509-public_key/README.md), the public half of a key on a token, nor by a class with `verify`
and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any verifying key: how many of the signatures are the key's over the note
int count_valid(const req::declares<crypto::family::verifier> auto& key, const string& note,
                const vector<vector<byte>>& signatures) {
    int n = 0;
    for (const auto& s : signatures) {
        n += key.verify(note.as_span(), s) ? 1 : 0;
    }
    return n;
}

int main() {
    auto key = crypto::p256::private_key::generate();
    auto other = crypto::p256::private_key::generate();
    const string release = "release 1.4.2";
    vector<vector<byte>> signatures = {key.sign(release.as_span()), other.sign(release.as_span()),
                                       key.sign(string("release 1.4.3").as_span())};
    println("{}", count_valid(key.public_key(), release, signatures));
    println("{} {}", req::declares<crypto::cose::key, crypto::family::verifier>,
            req::declares<crypto::x25519::public_key, crypto::family::verifier>);
}
```

Output:

```text
1
true false
```

## See also

- [The families of crypto](README.md)
- [signer](signer.md): the keys whose signatures these check
- [public_key](public_key.md): the family of the public keys, verifying or not
- [req::declares](../../core/req/declares.md)
