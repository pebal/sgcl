[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md)

# sgcl::crypto::jose::jwk

```cpp
#include <sgcl/crypto/jose.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::jose {
    class jwk {
    public:
        struct options;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::jose::jwk` is a JSON Web Key (RFC 7517): one key of any kind the module has, public or private —
P-256, P-384, P-521, RSA, Ed25519, X25519, Ed448, X448 or a symmetric key's octets — with its JWK members (`kid`, `use`, `alg`,
`key_ops`, `x5c` and any other). It is made from a key of the module, generated for an algorithm, or read from a
JWK's JSON or a private key's PEM, and it signs, verifies, encrypts and decrypts in [jws](../jose-jws/README.md),
[jwe](../jose-jwe/README.md) and [jwt](../jose-jwt/README.md). Go's `go-jose` has it as `JSONWebKey`.

## Rules

- **A handle of one word.** A copy is the same key, and a move is a copy: a key moved from stays the key it was. The
  object is immutable: `kid`, `alg` and `use` are given when it is made ([options](../jose-jwk-options.md)) or read.
  Reading from many threads at once is safe.
- **The key lies in plain memory**, never in managed memory: its private half (a scalar, a seed, RSA's numbers, the
  octets) is read from a JWK's text straight into plain memory and written out only into a
  [secret_text](../secret_text/README.md) ([to_private_json](to_private_json.md), [to_pem](to_pem.md)).
- **[close](close.md) ends the key's work.** It zeroes and frees the key at once, or, when a use runs on another
  thread, that use does it as it ends; it never waits. It closes the key for every copy of the handle and for every
  [jwk_set](../jose-jwk_set/README.md) that holds it, and a second call does nothing. After it an operation with an
  [expected](../../core/expected/README.md) answers [errc::closed](../errc.md) ([jws::verify](../jose-jws/verify.md),
  [jwt::verify](../jose-jwt/verify.md), [jwe::decrypt](../jose-jwe/decrypt.md)), one without an error channel throws
  `std::logic_error` ([public_key](public_key.md), [to_json](to_json.md), [to_private_json](to_private_json.md),
  [to_pem](to_pem.md), [thumbprint](thumbprint.md), [jws::sign](../jose-jws/sign.md),
  [jws::sign_json](../jose-jws/sign_json.md), [jwt::sign](../jose-jwt/sign.md),
  [jwe::encrypt](../jose-jwe/encrypt.md)), and the public facts stay: [kid](kid.md), [alg](alg.md), [use](use.md) and
  [parameters](parameters.md) and [type](type.md) as before, [crv](crv.md) from the public members,
  [is_private](is_private.md) `false`. Without `close()` the key is zeroed by its own destructor when the last
  handle's state is collected, which may be long after its use.
- **What a key may do** is said by its members: its `alg` pins the one algorithm it works with, its `use` (`sig`,
  `enc`) and `key_ops` limit what it is for; an `alg` the module does not have leaves a key that does nothing
  ([the rules of jose](../jose.md#rules)).

## How it works

Every use of the key is synchronous on the calling thread, and what keeps [close](close.md) apart from the uses
costs:

- the key, one word of its state, which stays a block of 64 bytes;
- a thread that uses keys, one block of 336 bytes of plain memory on arm64 (208 on x86-64, computed, not yet
  measured), made at its first use, never freed and handed to a later thread when its thread ends (a use after that,
  from a `thread_local`'s destructor, borrows a free block for itself), so there are never more blocks than threads
  that used keys at once;
- a use, no allocation and no lock: a store into its thread's block as it enters and another as it leaves, two keys
  at most held at once ([operator==](operator_cmp.md) holds both of its keys);
- [close](close.md), no lock and no wait: a look at every thread's block, the last use to end zeroing the key.

What is public about a key needs no use: [kid](kid.md), [alg](alg.md), [use](use.md), [parameters](parameters.md) and
[type](type.md) read the state alone. In managed memory, as the tests measure it, a key is its state, one block of 64
bytes; an oct key keeps its JSON beside it, 60 bytes more for a minimal one; a key made by
[public_key](public_key.md) nothing more; and a [jwk_set](../jose-jwk_set/README.md) 32 bytes a key for its slot.

## Member types

| Type | Definition |
|---|---|
| [options](../jose-jwk-options.md) | `kid`, `alg` and `use` of a key made by the program |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](jose-jwk.md) | a key of the module's, private (moved in) or public |
| [symmetric](symmetric.md) | a symmetric key of the program's octets (static) |
| [generate](generate.md) | a new key fit for an algorithm (static) |
| [parse](parse.md) | a JWK's JSON, public or private (static) |
| [from_pem](from_pem.md) | a private key's PEM (static) |

#### Observers

| Function | Description |
|---|---|
| [type](type.md) | `kty`: the kind of the key |
| [is_private](is_private.md) | checks whether the key has its private half |
| [kid](kid.md) | `kid` |
| [alg](alg.md) | `alg`: the one algorithm the key is for |
| [use](use.md) | `use`: `sig` or `enc` |
| [crv](crv.md) | `crv`: the curve |
| [parameters](parameters.md) | every public member, as read or made |
| [thumbprint](thumbprint.md) | the JWK thumbprint (RFC 7638) |
| [operator==](operator_cmp.md) | checks whether two are the same key |

#### Conversions

| Function | Description |
|---|---|
| [public_key](public_key.md) | the public half |
| [to_json](to_json.md) | the public JWK's JSON |
| [to_private_json](to_private_json.md) | the JWK's JSON with its private members, in a `secret_text` |
| [to_pem](to_pem.md) | a private key's PKCS #8 PEM, in a `secret_text` |

#### Closing

| Function | Description |
|---|---|
| [close](close.md) | the end of the key's work: its key zeroed, for every copy |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7517 A.2's private key
    auto key = crypto::jose::jwk::parse(R"({"kty":"EC","crv":"P-256",
        "x":"MKBCTNIcKUSDii11ySs3526iDZ8AiTo7Tu6KPAqv7D4",
        "y":"4Etl6SRW2YiLUrN5vfvVHuhp7x8PxltmWWlbbM4IFyM",
        "d":"870MB6gfuTJ4HtUnUvYMyJpr5eUZNP4Bk43bVdj3eAE","use":"enc","kid":"1"})");
    println("{} {} {}", key->crv(), key->kid(), key->is_private());
    println("{}", key->to_json());
    println("{}", key->thumbprint());
}
```

Output:

```text
P-256 1 true
{"kty":"EC","crv":"P-256","x":"MKBCTNIcKUSDii11ySs3526iDZ8AiTo7Tu6KPAqv7D4","y":"4Etl6SRW2YiLUrN5vfvVHuhp7x8PxltmWWlbbM4IFyM","use":"enc","kid":"1"}
cn-I_WNMClehiVp51i_0VpOENW1upEerA8sEam5hn-s
```

## See also

- [jwk_set](../jose-jwk_set/README.md): the keys of an issuer
- [key_type](../jose-key_type.md)
- [sgcl::crypto::jose](../jose.md)
