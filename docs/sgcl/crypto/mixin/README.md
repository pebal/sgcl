[sgcl](../../README.md) › [crypto](../README.md) › mixin

# sgcl::crypto::mixin

```cpp
#include <sgcl/crypto/mixin/aead.h>          // namespace sgcl::crypto::mixin; or <sgcl/crypto.h>
#include <sgcl/crypto/mixin/private_key.h>   // namespace sgcl::crypto::mixin; or <sgcl/crypto.h>
```

The keys and the ciphers of the module form families ([the families of crypto](../family/README.md)): the private
keys, the AEADs and seven more. A **mixin** of crypto is a **provider**: a base class a member names itself as the
argument of (`class aes_gcm : public mixin::aead<aes_gcm>`), which carries what the members of a family share beside
their own primitives, once — the PEM and sealed forms of a private key over its PKCS #8, and the forms and the checks
of an AEAD over its two operations on raw bytes. It is the pattern of the [mixins of core](../../core/mixin/README.md),
of [io](../../io/mixin/README.md), of [encoding](../../encoding/mixin/README.md) and of
[hash](../../hash/mixin/README.md): a flat CRTP base, no virtual method, no state.

A provider declares nothing: the class lists its families in its own line,
`using families = sgcl::families<crypto::family::aead>;`, and that line, with the contract, is what a function asks
for ([req::declares](../../core/req/declares.md)). A class may derive a provider and get none of its forms:
the keys of ML-DSA, SLH-DSA and HPKE derive [private_key](private_key/README.md) and have no PKCS #8 form here. The
other seven families have no provider: their members share the shape of a call and not a body.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [private_key](private_key/README.md) the class's `to_pkcs8_der()` and
  `from_pkcs8_der(der)`, [aead](aead/README.md) the class's two private operations on raw bytes and its sizes.
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name: a key's own `to_pkcs8_der()` and `from_pkcs8_der(der)` hide the provider's forms
  under a password, which it names beside them with `using`.
- **The forms are inline over the class's own work** and add only the work of their own kind: the PEM's base64 and
  the encryption under a password, the AEAD's checks of the nonce and the output. A call through a provider is a
  static call.
- **An empty base.** A member keeps its size, its layout and its manners: a key stays move-only, an AEAD keeps its
  own copy, deleted or defaulted.
- **Nothing taken by value.** The provider's default constructor is public and its copy constructor and assignment
  protected, so that a provider is never copied apart from its class.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [aead](aead/README.md) | `sgcl/crypto/mixin/aead.h` | the forms every AEAD shares, Go's `cipher.AEAD`: `seal`, `open`, `seal_to`, `open_to`, over the class's two operations; the provider of [family::aead](../family/aead.md) |
| [private_key](private_key/README.md) | `sgcl/crypto/mixin/private_key.h` | the PEM and sealed forms of a private key with a PKCS #8 form: `from_pem`, `from_pkcs8_der`, `to_pem`, `to_pkcs8_der`; the provider of [family::private_key](../family/private_key.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| the seven AEADs ([aes_gcm](../aes_gcm/README.md) and the rest) | aead | `seal`, `open`, `seal_to`, `open_to`, each with and without additional data |
| the private keys of Ed25519, Ed448, X25519, X448, RSA, and the ECDSA and ECDH keys of the NIST curves ([p256::private_key](../p256-private_key/README.md) and the rest) | private_key | `from_pem`, `from_pkcs8_der` under a password, `to_pem`, `to_pkcs8_der` under a password |
| the private keys of ML-DSA, SLH-DSA and HPKE ([mldsa65::private_key](../mldsa65-private_key/README.md) and the rest) | private_key | nothing: they have no PKCS #8 form here |

## See also

- [the families of crypto](../family/README.md): the contracts, and what each class declares
- [the mixins of hash](../../hash/mixin/README.md): the provider the digests of crypto derive
- [sgcl::crypto](../README.md)
- `tests/crypto/families.cpp`: every member, the providers' form, the forms on a class of the test's own
