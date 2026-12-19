[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::key_agreement

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct key_agreement;  // shared_secret(peer) const -> expected, peer of public_key()'s type
}
```

The family of the keys of a key agreement: whatever agrees on a shared secret with a peer's public key of its own
kind, as both sides of an exchange do, and declares the family in one line. Its members are
[x25519::private_key](../x25519-private_key/README.md), [x448::private_key](../x448-private_key/README.md) and the
ECDH keys of [P-256, P-384 and P-521](../p256-ecdh_key/README.md). It is what Go's `ecdh.PrivateKey.ECDH` is, asked
for statically. The family is static: a function over it takes the full class and calls its operations through its
own type.

## Contract

What a function over `const req::declares<crypto::family::key_agreement> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `public_key()` | `public_key() const` | the key's public half, what the peer is given, and the type of a peer | required | the member's |
| `shared_secret(peer)` | `shared_secret(peer) const`, `peer` of the type `public_key()` gives, an `expected` | the shared secret, an `expected<secret<N>, error>` in every member (32 bytes of X25519, 56 of X448, the x-coordinate of the point on a NIST curve); `errc::invalid_key` where it would be all zeros or the identity | required | a scalar multiplication |

The contract asks for no `noexcept`.

## Implications

`key_agreement` implies nothing and is implied by nothing. Every member is also a [private_key](private_key.md) by
its own line, and its peers are [public_key](public_key.md)s. An ECDSA key is no key agreement:
[p256::private_key::to_ecdh](../p256-private_key/to_ecdh.md) gives its ECDH key. ML-KEM is a KEM, another shape, the
families [encapsulator](encapsulator.md) and [decapsulator](decapsulator.md).

## Provider

None. Each curve computes in a way of its own.

## Value

None. Nothing in the library keeps a key agreement whose kind it does not know; a protocol names the group it agrees
in.

## The form of a function

- A function over any key agreement takes the full class,
  `const req::declares<crypto::family::key_agreement> auto& key`, and the peer of the type of its public half,
  `const decltype(key.public_key())& peer`, and calls `key.shared_secret(peer)`: the class's own member runs, a
  static call, and nothing is made at the call. A peer of another kind does not compile: an X25519 key agrees with
  an `x25519::public_key`, a P-256 key with a `p256::public_key`.
- The secret is not a key: it goes through a key derivation ([hkdf](../hkdf/README.md)) with what both sides know
  before a cipher uses it. It is a [secret\<N\>](../secret/README.md), never in managed memory.
- A test checks membership with `static_assert(req::declares<T, crypto::family::key_agreement>)`, and its negation
  for a type outside the family: a signing key, an ML-KEM key, [hpke::private_key](../hpke-private_key/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::key_agreement>;`, a `const`
`public_key()` and a `const` `shared_secret` of a key of that type giving an `expected`; every function of the form
above takes it then.

## Satisfied by

- [x25519::private_key](../x25519-private_key/README.md), [x448::private_key](../x448-private_key/README.md);
- [p256::ecdh_key](../p256-ecdh_key/README.md) and those of [p384](../p384.md) and [p521](../p521.md);
- a class with the line, `public_key()` and `shared_secret`.

Not by an ECDSA key ([p256::private_key](../p256-private_key/README.md)), by an ML-KEM key, by
[hpke::private_key](../hpke-private_key/README.md), whose agreement is inside the setup of a recipient, nor by a
class with `shared_secret` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any key agreement: a key of 32 bytes for a cipher, the secret put through HKDF
crypto::secret_bytes session_key(const req::declares<crypto::family::key_agreement> auto& mine,
                                 const decltype(mine.public_key())& peer) {
    auto shared = mine.shared_secret(peer);
    return crypto::hkdf_sha256::derive({}, *shared, string("session v1").as_span(), 32);
}

int main() {
    auto alice = crypto::x25519::private_key::generate();
    auto bob = crypto::x25519::private_key::generate();
    println("{}", session_key(alice, bob.public_key()) == session_key(bob, alice.public_key()));
    auto carol = crypto::p384::ecdh_key::generate();
    auto dave = crypto::p384::ecdh_key::generate();
    println("{}", session_key(carol, dave.public_key()) == session_key(dave, carol.public_key()));
    println("{} {}", req::declares<crypto::x448::private_key, crypto::family::key_agreement>,
            req::declares<crypto::ed25519::private_key, crypto::family::key_agreement>);
}
```

Output:

```text
true
true
true false
```

## See also

- [The families of crypto](README.md)
- [private_key](private_key.md): the family every key agreement is also of
- [encapsulator](encapsulator.md), [decapsulator](decapsulator.md): ML-KEM, a KEM
- [hkdf](../hkdf/README.md): the derivation a shared secret goes through
- [req::declares](../../core/req/declares.md)
