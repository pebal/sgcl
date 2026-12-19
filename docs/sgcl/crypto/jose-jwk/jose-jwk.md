[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk](README.md)

# sgcl::crypto::jose::jwk::jwk

```cpp
template<class K>
explicit jwk(K key);                             // (1)
template<class K>
explicit jwk(K key, const options& o);           // (2)
template<class K>
explicit jwk(const K& key);                      // (3)
template<class K>
explicit jwk(const K& key, const options& o);    // (4)
jwk(const jwk& other) noexcept;                  // (5)
explicit jwk(string_view text);                  // (6)
template<size_t N>
explicit jwk(const char (&text)[N]);             // (7)
jwk(std::nullptr_t) = delete;                    // (8)
```

- (1–2) A private key of the module, moved in: the key is moved into plain memory and its source left empty, as a move
  of a key leaves it. The key is a [family::private_key](../family/private_key.md) of a kind JOSE has (RFC 7518
  §6, RFC 8037 §2): P-256, P-384, P-521, RSA, Ed25519, Ed448, X25519 or X448, the kinds asked before the family; a key
  of another kind, ML-DSA, SLH-DSA, HPKE or a key of the program's own, does not compile.
- (3–4) A public key, copied: a [family::public_key](../family/public_key.md) of the same eight kinds.
5. The same key: a copy of the handle. A move is this copy.
6. The key of a JWK's JSON the program spells: [parse](parse.md)'s value. Input is parsed; a text the program itself
   wrote is constructed. The text is given as a [string_view](../../core/aliases.md), which every text converts to: a
   string or a piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL. It is read where it lies and
   not kept, as [parse](parse.md) reads it: a [secret_text](../secret_text/README.md) is given as its
   [as_string_view](../secret_text/as_string_view.md).
7. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (6), so an
   array never decays to a pointer read to its NUL.
8. Deleted: `jose::jwk(nullptr)` does not compile, nor does `jose::jwk(0)`, which would otherwise reach the text's
   view.

- (1–4) The key's JWK members are its own (`kty`, `crv`, `x`, `y`, `n`, `e`) and those of `o`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |
| `o` | `kid`, `alg` and `use` ([options](../jose-jwk-options.md)) |
| `other` | another jwk |
| `text` | the JSON of one JWK |

## Complexity

Constant, but for an RSA key: linear in its size (its modulus is checked against the fingerprint of CVE-2017-15361);
(6–7) linear in the text's length besides.

## Exceptions

- (1–4) `std::logic_error` for a key moved from.
- (5) None.
- (6–7) `bad_expected_access<crypto::error>` with [parse](parse.md)'s error for a text that does not read.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <concepts>

using namespace sgcl;

int main() {
    auto ed = crypto::ed25519::private_key::generate();
    auto pub = ed.public_key();
    crypto::jose::jwk signer(std::move(ed), {.kid = "k1"});
    crypto::jose::jwk verifier(pub, {.kid = "k1"});
    println("{} {}", signer.is_private(), verifier.is_private());
    println("{}", signer.public_key() == verifier);
    println("{} {}", std::constructible_from<crypto::jose::jwk, crypto::x448::private_key>,
            std::constructible_from<crypto::jose::jwk, crypto::mldsa65::public_key>);
}
```

Output:

```text
true false
true
true false
```

## See also

- [generate](generate.md): a new key for an algorithm
- [parse](parse.md): a key of a JWK's JSON
- [sgcl::crypto::jose::jwk](README.md)
