[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jws](README.md)

# sgcl::crypto::jose::jws::verify

```cpp
[[nodiscard]] static expected<vector<byte>, error> verify(string_view text,                 // (1)
                                                          const jwk& key) noexcept;
[[nodiscard]] static expected<vector<byte>, error> verify(string_view text,                 // (2)
                                                          const jwk_set& keys) noexcept;
[[nodiscard]] expected<vector<byte>, error> verify(const jwk& key) const noexcept;          // (3)
[[nodiscard]] expected<vector<byte>, error> verify(const jwk_set& keys) const noexcept;     // (4)
```

The payload, when a signature of the JWS verifies under the key, with an algorithm the key allows: the key's `alg`
when it has one, else the algorithms of its kind ([the rules of jose](../jose.md#rules)). Of several signatures, one
that verifies is enough.

- (1–2) Read the text first, as [parse](parse.md) reads it: the one line.
- (3–4) This JWS, read before.
- (2), (4) Under a key of the set: the keys of the signature's `kid` when it names one, every key when it does not. A
  set that mixes symmetric keys with public ones is refused, and so is a kid that two keys have. A key that was
  closed ([jwk::close](../jose-jwk/close.md), [jwk_set::close](../jose-jwk_set/close.md)) is passed over: when no
  open key of the set fits the signature and a closed one was among those it could have been, or a key is closed
  between its choice and its check, the answer is `errc::closed`.

## How it works

(1–2) read the text once, as [parse](parse.md) reads it: a general serialization of more than 64 signatures is
refused before any signature is decoded, and the payload is decoded once. A signature's signing input, the protected
header, a dot and the payload, is hashed in parts and never built: once for each distinct protected header and hash,
the digest shared by every signature of that header and by every key of a set; an HMAC tag once for each key and
header. An Ed25519 signature has its input built, into one buffer for all of them, as Ed25519 takes the message
whole and hashes it itself: one payload of memory more. A signature that repeats an earlier one exactly (its
protected header, its value and its unprotected header) is not checked again: its verdict is the earlier one's.
Beyond the payload, each signature costs its own bytes, never a copy of the payload. (2) and (4) hold one key of
the set at a time, in use only while it is read: a [close](../jose-jwk/close.md) of another key while the call runs
zeroes that key at once.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the JWS, compact or JSON |
| `key` | the key: a public key, a private one (its public half verifies), or an oct key |
| `keys` | the keys |

## Return value

The payload, or an error: what [parse](parse.md) refuses (a general serialization of more than 64 signatures among
it, `errc::unsupported`); `errc::invalid_key` for a key that may not verify (its `use`, `key_ops` or `alg` forbid it,
an HMAC key shorter than the digest, RSA under 2048 bits, the set refused); `errc::verification` for a signature that
does not verify, or an algorithm the key does not allow (`none` among them); `errc::closed` for a key after its
[close](../jose-jwk/close.md), and under a set as the description says.

## Complexity

Linear in the length of the JWS to read it, plus the payload hashed once for each distinct protected header among
the signatures that fit the key (at most 64; for HMAC under a set, once for each key tried and header), plus a
public-key operation for each distinct signature tried (an Ed25519 one hashes the payload itself).

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::rs256);
    auto token = crypto::jose::jws::sign(string("transfer 10").as_span(), key);
    println("{}", string(crypto::jose::jws::verify(token, key.public_key()).value()));

    // a token claiming HS256 under the public key's JSON as an HMAC key: the key is RS256's
    auto confused = crypto::jose::jwk::symmetric(key.public_key().to_json().as_span());
    auto forged = crypto::jose::jws::sign(string("transfer 10000").as_span(), confused);
    println("{}", crypto::jose::jws::verify(forged, key.public_key()).error().message());
}
```

Output:

```text
transfer 10
sgcl::crypto::jose: JWS: the key is for another algorithm
```

## See also

- [jwt::verify](../jose-jwt/verify.md): a token's signature and claims
- [sgcl::crypto::jose::jws](README.md)
