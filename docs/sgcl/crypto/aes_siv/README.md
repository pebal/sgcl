[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::aes_siv

```cpp
#include <sgcl/crypto/siv.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class aes_siv
    : public mixin::aead<aes_siv> {
    public:
        using families = sgcl::families<family::aead>;
    };
}
```

`sgcl::crypto::aes_siv` is AES-SIV of [RFC 5297](https://www.rfc-editor.org/rfc/rfc5297), the AEADs
AEAD_AES_SIV_CMAC_256, _384 and _512 of RFC 5116: an AEAD that survives a repeated nonce, and, with an empty nonce,
deterministic authenticated encryption, the same plaintext and associated data sealing to the same bytes under one
key (RFC 5297 §1.3.2) — for keys wrapped and records sealed where no nonce can be kept. A synthetic IV of 16 bytes,
an AES-CMAC chain (S2V) over the associated data, the nonce and the plaintext, is both the tag and the counter of
AES-CTR; the output is that IV first and the ciphertext after it, as RFC 5297 §6 writes it. The interface is the
module's AEAD, [mixin::aead](../mixin/aead/README.md): `seal`, `open`, `seal_to`, `open_to`, the SIV standing first
where the other AEADs' tag follows. Its first user is NTS
([net::ntp](../../net/ntp/README.md), RFC 8915): its cookies and its packets are sealed with AEAD_AES_SIV_CMAC_256.
Go's standard library has no SIV; Tink and OpenSSL 3 do.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A repeated nonce gives away only equality**: two messages with the same plaintext, nonce and associated data
  seal to the same bytes, and nothing else leaks; a nonce of any length, or none.
- **The associated data is one component of S2V**, also when empty: a message sealed with empty associated data and
  one sealed with none are the same thing here. RFC 5297 allows several components; the class takes one (NTS needs
  one), so a program that has several joins them under its own framing.
- **Open decrypts, then checks**: the SIV is over the plaintext, so [open](../mixin/aead/open.md) runs the cipher
  first, recomputes S2V over what it made, compares in constant time and, when it does not match, zeroes what it
  wrote and returns `errc::authentication`.
- **The output apart from the nonce and the associated data**: [open_to](../mixin/aead/open_to.md) writes the
  plaintext before S2V reads them, so `seal_to` and `open_to` refuse an `out` over either (`invalid_argument`), where
  the other AEADs of the mixin take it. In place, `out` the input itself, is taken: `seal_to` moves the plaintext 16
  bytes on and encrypts it there, so that the SIV stands first.
- **The contract's messages are the mixin's**: "the output holds fewer bytes than the plaintext and the tag", the
  SIV being the tag.
- **Keys of 32, 48 or 64 bytes**: two AES keys of 128, 192 or 256 bits, the MAC's first half, the cipher's second.
- **The key lives in the object**: move-only, [clone](clone.md) for a copy, zeroed by its destructor and by a move
  out of it. One object seals and opens from any number of threads.

## How it works

A seal runs S2V: AES-CMAC under the first half of the key of a zero block, then of the associated data, doubled in
GF(2^128) between the steps, the nonce the same way when there is one, and the plaintext last, XORed into the end of
the chain when it is 16 bytes or more, padded and doubled otherwise; the CMAC is streamed through AES-CBC-MAC, never
building a copy of its input. Its result, the SIV, with bits 31 and 63 of its last 64 cleared, is the counter of
AES-CTR under the second half. A message costs two AES passes over the plaintext (the MAC and the cipher) and one
over the associated data and the nonce, on AESE/AESMC on arm64 and AES-NI on x86-64 (bitsliced AES elsewhere, in
constant time), and one allocation, the output vector; [seal_to](../mixin/aead/seal_to.md) and
[open_to](../mixin/aead/open_to.md) allocate nothing. Measured against OpenSSL 3's EVP AES-128-SIV, keyed per message: 3.2 times faster at 1 KiB, 16 % faster at
16 KiB.

For nonces that never repeat and a tag after the ciphertext, [aes_gcm](../aes_gcm/README.md) is a single pass; for a
nonce-misuse-resistant AEAD with a nonce of 12 bytes and its tag after the ciphertext,
[aes_gcm_siv](../aes_gcm_siv/README.md).

## Member objects

| Constant | Value | Description |
|---|---|---|
| `tag_size` | `16` | the bytes of the SIV, `static constexpr size_t` |
| `overhead` | `16` | what seal adds to the plaintext, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](aes_siv.md) | sets up the key, or takes another object's over |
| `(destructor)` | overwrites the keys with zeros |
| [operator=](operator_assign.md) | takes another object's key over |
| [from_key](from_key.md) | sets up a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a copy of the key, made on purpose |
| [key_size](key_size.md) | 32, 48 or 64; 0 after a move |

#### From crypto::mixin::aead

The calls every AEAD of the module shares ([mixin::aead](../mixin/aead/README.md)), the SIV standing first.

| Function | Description |
|---|---|
| [seal](../mixin/aead/seal.md) | the SIV and the ciphertext, into a new vector |
| [open](../mixin/aead/open.md) | checks the SIV and decrypts into a new vector, or `errc::authentication` |
| [seal_to](../mixin/aead/seal_to.md) | seals into the caller's buffer, in place too |
| [open_to](../mixin/aead/open_to.md) | opens into the caller's buffer, in place too |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 5297 Appendix A.1: deterministic, no nonce
    vector<byte> key = encoding::hex::decode(
        "fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff").value();
    vector<byte> aad = encoding::hex::decode("101112131415161718191a1b1c1d1e1f2021222324252627").value();
    vector<byte> text = encoding::hex::decode("112233445566778899aabbccddee").value();
    crypto::aes_siv siv(key);
    auto sealed = siv.seal({}, text, aad);
    println(encoding::hex::encode(sealed));
    println("{}", siv.open({}, sealed, aad).value() == text);
}
```

Output:

```text
85632d07c6e8f37f950acd320a2ecc9340c02b9690c4dc04daef7f6afe5c
true
```

## See also

- [mixin::aead](../mixin/aead/README.md): seal and open, the contract, in place
- [aes_gcm_siv](../aes_gcm_siv/README.md): RFC 8452's nonce-misuse-resistant AEAD
- [aes_cmac](../aes_cmac/README.md): the MAC inside S2V
- [aes_kw](../aes_kw/README.md): key wrap, the other deterministic way to seal a key
- [net::ntp](../../net/ntp/README.md): NTS, its first user
- [family::aead](../family/aead.md): the AEADs, and a function over any of them
- [The module](../README.md)
