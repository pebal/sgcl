[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::aes_gcm_siv

```cpp
#include <sgcl/crypto/gcm_siv.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class aes_gcm_siv
    : public mixin::aead<aes_gcm_siv> {
    public:
        using families = sgcl::families<family::aead>;
    };
}
```

`sgcl::crypto::aes_gcm_siv` is AES-GCM-SIV of [RFC 8452](https://www.rfc-editor.org/rfc/rfc8452): an AEAD that
survives a repeated nonce. The tag is a pseudorandom function of the nonce, the additional data and the plaintext
(POLYVAL under a key of the message, then AES), and the plaintext is encrypted in counter mode from the tag; two
messages sealed under one key and one nonce give away only whether they were the same, where AES-GCM would give away
the key of its MAC and let anyone forge. Keys of 128 and 256 bits, a nonce of 12 bytes, a tag of 16. It is the AEAD
for nonces a program cannot be sure of: random ones on many machines, a counter that may be restored from a backup,
a key wrapped twice. Google's Tink has it; Go's standard library does not. The interface is the module's AEAD,
[mixin::aead](../mixin/aead/README.md).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A repeated nonce is not a catastrophe, but not free either**: the same message under the same nonce seals to
  the same bytes, which an observer sees. Random nonces of 12 bytes are safe for far more messages under one key
  than under GCM (the bounds of RFC 8452 §9).
- **Each message derives its own keys** (RFC 8452 §4): four AES blocks (six for a 256-bit key) give POLYVAL's key
  and the encryption key, whose schedule is then set up. That costs a short message a few hundred cycles more than
  GCM; a long one hardly notices.
- **Open decrypts, then checks.** The tag is over the plaintext, so `open` decrypts first, compares the tag in
  constant time and, when it does not match, zeroes what it wrote and returns `errc::authentication`: an open in
  place leaves zeros where the sealed data was. The nonce and the additional data are read before the first byte
  is written, so the plaintext may lie over them.
- **Keys of 16 or 32 bytes**: RFC 8452 has no AES-192.
- **The key lives in the object**: move-only, [clone](clone.md) for a copy, zeroed by its destructor and by a move
  out of it, the keys of each message zeroed when the call returns. One object seals and opens from any number of
  threads.
- **Constant time**: AES on AESE/AESMC on arm64 (AES-NI on x86-64), eight blocks at a time; POLYVAL on PMULL
  (PCLMULQDQ), eight blocks per reduction, with no reversal of bits or bytes, its Montgomery reduction two
  carry-less products; bitsliced AES and integer carry-less products elsewhere.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `nonce_size` | `12` | the bytes of a nonce, `static constexpr size_t` |
| `tag_size` | `16` | the bytes of a tag, `static constexpr size_t` |
| `overhead` | `16` | what seal adds to the plaintext, `static constexpr size_t` |
| `max_plaintext_size` | `uint64_t(1) << 36` | the longest plaintext (RFC 8452 §6), `static constexpr uint64_t` |
| `max_aad_size` | `uint64_t(1) << 36` | the longest additional data (RFC 8452 §6): longer is `length_error` at seal and `errc::authentication` at open, `static constexpr uint64_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](aes_gcm_siv.md) | sets up the key, or takes another object's over |
| `(destructor)` | overwrites the round keys with zeros |
| [operator=](operator_assign.md) | takes another object's key over |
| [from_key](from_key.md) | sets up a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a copy of the key, made on purpose |
| [key_size](key_size.md) | 16 or 32; 0 after a move |

#### From crypto::mixin::aead

The calls every AEAD of the module shares ([mixin::aead](../mixin/aead/README.md)).

| Function | Description |
|---|---|
| [seal](../mixin/aead/seal.md) | encrypts and authenticates into a new vector: the ciphertext and the tag |
| [open](../mixin/aead/open.md) | checks the tag and decrypts into a new vector, or `errc::authentication` |
| [seal_to](../mixin/aead/seal_to.md) | encrypts and authenticates into the caller's buffer, in place too |
| [open_to](../mixin/aead/open_to.md) | checks the tag and decrypts into the caller's buffer, in place too |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8452 Appendix C.1: the key 01 00 ... 00, the nonce 03 00 ... 00
    vector<byte> key = encoding::hex::decode("01000000000000000000000000000000").value();
    vector<byte> nonce = encoding::hex::decode("030000000000000000000000").value();
    crypto::aes_gcm_siv siv(key);
    vector<byte> text = encoding::hex::decode("0100000000000000").value();
    auto sealed = siv.seal(nonce, text);
    println(encoding::hex::encode(sealed));

    // the same nonce again: the same message seals to the same bytes, and that is all it tells
    println("{}", siv.seal(nonce, text) == sealed);
    println("{}", siv.open(nonce, sealed).value() == text);
}
```

Output:

```text
b5d839330ac7b786578782fff6013b815b287c22493a364c
true
true
```

## See also

- [mixin::aead](../mixin/aead/README.md): seal and open, the contract, in place
- [aes_gcm](../aes_gcm/README.md): the AEAD of TLS, for nonces that never repeat
- [xchacha20_poly1305](../xchacha20_poly1305/README.md): random nonces of 24 bytes
- [family::aead](../family/aead.md): the AEADs, and a function over any of them
- [The module](../README.md)
