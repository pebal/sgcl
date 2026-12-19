[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::aead

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct aead;  // seal(nonce, plaintext[, aad]), open(nonce, sealed[, aad]), seal_to(out, nonce, plaintext),
                  // open_to(out, nonce, sealed), each const
}
```

The family of the authenticated ciphers: whatever seals a plaintext under its key and a nonce, with a tag that
authenticates it together with additional data sent in the clear, opens it back only when nothing of it was changed,
and declares the family in one line. Its members are the seven AEADs of the module, [aes_gcm](../aes_gcm/README.md),
[aes_gcm_siv](../aes_gcm_siv/README.md), [aes_ccm](../aes_ccm/README.md), [aes_ocb](../aes_ocb/README.md),
[aes_siv](../aes_siv/README.md), [chacha20_poly1305](../chacha20_poly1305/README.md) and
[xchacha20_poly1305](../xchacha20_poly1305/README.md). It is Go's `cipher.AEAD`, asked for statically. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::aead> auto&` may call; each member is `const`, and every
argument a `span`, `span<const byte>` for the nonce, the plaintext, the sealed data and the additional data, read
during the call, `span<byte>` for the output.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `seal(nonce, plaintext)` | `seal(nonce, plaintext) const`, exactly `vector<byte>` | the plaintext encrypted and authenticated: the ciphertext and the tag | required | linear in the plaintext |
| `seal(nonce, plaintext, aad)` | `seal(nonce, plaintext, aad) const`, exactly `vector<byte>` | the same, the additional data authenticated with it | required | linear in the plaintext and the additional data |
| `open(nonce, sealed)` | `open(nonce, sealed) const`, exactly `expected<vector<byte>, error>` | the plaintext, or `errc::authentication` when the tag does not match | required | linear in the sealed data |
| `open(nonce, sealed, aad)` | `open(nonce, sealed, aad) const`, exactly `expected<vector<byte>, error>` | the same, under the additional data | required | linear in the sealed data and the additional data |
| `seal_to(out, nonce, plaintext)` | `seal_to(out, nonce, plaintext) const`, exactly `size_t` | sealed into the caller's buffer, nothing allocated; the bytes written | required | linear in the plaintext |
| `open_to(out, nonce, sealed)` | `open_to(out, nonce, sealed) const`, exactly `expected<size_t, error>` | opened into the caller's buffer; the plaintext's length, or `errc::authentication` | required | linear in the sealed data |

The contract asks for no `noexcept`.

The nonce and the tag differ by AEAD: the nonce is exactly `nonce_size` bytes for most, 7 to 13 for aes_ccm, 1 to
15 for aes_ocb, any length for aes_siv, which has no `nonce_size`; the tag of aes_ccm and aes_ocb is chosen when the
key is made. The constants (`nonce_size`, `tag_size`, `max_plaintext_size`) and the forms of `seal_to` and
`open_to` with additional data are the members' and outside the contract. A broken contract of the program — a
nonce of the wrong length, an output too small — is an exception; a forgery is an error, a value
([mixin::aead](../mixin/aead/README.md#rules)).

## Implications

`aead` implies nothing and is implied by nothing. A cipher without a tag is no AEAD: the
[stream_cipher](stream_cipher.md)s and the block modes, [aes_cbc](../aes_cbc/README.md) and
[aes_xts](../aes_xts/README.md).

## Provider

[mixin::aead\<D\>](../mixin/aead/README.md) gives a member the whole contract over the class's two operations on raw
bytes and its sizes: [seal](../mixin/aead/seal.md), [open](../mixin/aead/open.md),
[seal_to](../mixin/aead/seal_to.md) and [open_to](../mixin/aead/open_to.md), each with and without additional data,
the checks of the nonce, the room in the output and the overlap, and the zeroing of what a failed open would have
written. Every member derives it. It looks at no family and declares nothing.

## Value

None. Nothing in the library keeps an AEAD whose kind it does not know; a protocol names its cipher suite.

## The form of a function

- A function over any AEAD takes the full class, `const req::declares<crypto::family::aead> auto& aead`, and calls
  `aead.seal(nonce, plaintext)` and the other forms: the class's own members or its provider's run, a static call,
  inline where they are, and nothing is made at the call. It takes the nonce from its caller, and the room for the
  tag from what `seal` gives or from the class it knows.
- A test checks membership with `static_assert(req::declares<T, crypto::family::aead>)`, and its negation for a type
  outside the family: [aes_ctr](../aes_ctr/README.md), a class of the program with the six forms and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::aead>;`, and the six forms of the
contract; every function of the form above takes it then. It may derive [mixin::aead](../mixin/aead/README.md) for
the forms over two operations of its own on raw bytes.

## Satisfied by

- [aes_gcm](../aes_gcm/README.md), [aes_gcm_siv](../aes_gcm_siv/README.md), [aes_ccm](../aes_ccm/README.md),
  [aes_ocb](../aes_ocb/README.md), [aes_siv](../aes_siv/README.md),
  [chacha20_poly1305](../chacha20_poly1305/README.md), [xchacha20_poly1305](../xchacha20_poly1305/README.md);
- a class with the line and the six forms, with or without the provider.

Not by a cipher without a tag ([aes_ctr](../aes_ctr/README.md), [chacha20](../chacha20/README.md),
[aes_cbc](../aes_cbc/README.md), [aes_xts](../aes_xts/README.md)), nor by a class with `seal` and `open` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any AEAD: whether a header changed in transit is refused
bool refuses(const req::declares<crypto::family::aead> auto& aead, span<const byte> nonce) {
    string text = "attack at dawn";
    string header = "to: hq";
    string forged = "to: all";
    auto sealed = aead.seal(nonce, text.as_span(), header.as_span());
    return !aead.open(nonce, sealed, forged.as_span()) &&
           aead.open(nonce, sealed, header.as_span());
}

int main() {
    vector<byte> k =
        encoding::hex::decode("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    vector<byte> nonce = encoding::hex::decode("404142434445464748494a4b4c4d4e4f");
    println("{}", refuses(crypto::aes_gcm(k), nonce.as_span().first(12)));
    println("{}", refuses(crypto::aes_siv(k), nonce));
    println("{} {}", req::declares<crypto::aes_ocb, crypto::family::aead>,
            req::declares<crypto::aes_ctr, crypto::family::aead>);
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
- [mixin::aead](../mixin/aead/README.md): the provider, the forms and their contract
- [stream_cipher](stream_cipher.md): the ciphers without a tag
- [nonce_counter](../nonce_counter/README.md): nonces that never repeat under one key
- [req::declares](../../core/req/declares.md)
