[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::chacha20_poly1305

```cpp
#include <sgcl/crypto/chacha20_poly1305.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class chacha20_poly1305
    : public mixin::aead<chacha20_poly1305> {
    public:
        using families = sgcl::families<family::aead>;
    };
}
```

`sgcl::crypto::chacha20_poly1305` is ChaCha20-Poly1305 ([RFC 8439](https://www.rfc-editor.org/rfc/rfc8439)
§2.8), the other AEAD of TLS 1.3 and the one of WireGuard: ChaCha20 for secrecy, Poly1305 for integrity, a key of
256 bits, a nonce of 96, a tag of 128. It needs no special instructions to be constant-time: additions, XORs and
rotations, and a multiplication modulo 2^130 - 5. The interface is the module's AEAD,
[mixin::aead](../mixin/aead/README.md): `seal`, `open`, `seal_to`, `open_to`.

What Go's `golang.org/x/crypto/chacha20poly1305.New(key)` makes, with `from_key(key)` for a key that came with
data; Go's `KeySize`, `NonceSize` and `Overhead` are the constants `key_size`, `nonce_size` and `overhead`. The
same with a nonce of 24 bytes, which may be drawn at random, is
[xchacha20_poly1305](../xchacha20_poly1305/README.md).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A nonce must never repeat under one key.** A repeat gives away the XOR of the two plaintexts and the one-time
  Poly1305 key of that nonce, and with it forgeries. Give the key a [nonce_counter](../nonce_counter/README.md); 12 random
  bytes are safe for a limited number of messages only, as with [aes_gcm](../aes_gcm/README.md). Where a counter cannot be
  kept, [xchacha20_poly1305](../xchacha20_poly1305/README.md) takes random nonces safely: its `seal_random` draws one and
  writes it in front of the ciphertext.
- **The key lives in the object.** 32 bytes in the object's own memory, which the destructor and a move out of it
  overwrite with zeros; the object is move-only, and a copy is [clone](clone.md). As with every
  key object: on the stack or in a `unique_ptr`, not in a managed object, where it would stay in memory until the
  collector's cycle.
- **The state of a message** (the Poly1305 key, which is block 0 of the keystream, the powers of its r, and the
  keystream kept for the first blocks) lives on the stack for the call and is zeroed before it returns; no word of
  the key, the one-time key or the powers stays below the caller, measured on arm64 at 64, 1350 and 16 384 bytes.
  On arm64 a message over 192 bytes may leave the last round's words of some blocks on the thread's stack until
  the stack is overwritten: part of the keystream and, with known plaintext, two of the key's eight words.
- **A key from data is a value, a key in the program a contract**: [from_key](from_key.md) gives
  `errc::invalid_key` for a wrong length, the constructor throws `invalid_argument`.
- **Open is two passes**, the tag over the ciphertext first, then the decryption; nothing of a forgery is written
  ([mixin::aead](../mixin/aead/README.md)). A seal of 1 KiB or more is one pass on arm64
  ([How it works](#how-it-works)).
- **One object, any number of threads**: seal and open are `const` and keep nothing between calls.
- **Constant time on every path**: nothing branches on the key, the one-time key or the text, and no address
  depends on them; the paths differ by the length alone ([How it works](#how-it-works)).

## How it works

`seal_to` and `open_to` allocate nothing; `seal` and `open` allocate only their result. ChaCha20 makes block 0, whose first 32 bytes are the one-time Poly1305 key (r and s), in
the same batch as the first blocks of the text; Poly1305 then reads the additional data, the ciphertext and the two
lengths, each padded to 16 bytes, and the tag is h + s.

- **ChaCha20** on arm64 runs on NEON: four blocks at once "vertically" (register *i* holding word *i* of the four),
  two such groups side by side and a ninth block in general registers in the same loop, so that the integer units
  work while the vector units are full; the rotations by 16 and 8 are byte permutations, those by 12 and 7 a shift
  and a shift-insert. On x86-64 the same shape runs four blocks in SSE2 registers, eight in AVX2 ones where the
  processor has them. Under `SGCL_CRYPTO_PORTABLE` it is a block at a time in C++.
- **Poly1305 a block at a time** (every machine, a short message, the few blocks around the vector steps): h in
  two 64-bit words and a small third, r in two words whose clamping lets the products at 2^128 and above fold
  down by r1 + r1/4, so that a block is four products of 64 × 64 to 128 bits and two small ones, and the final
  reduction below p is selected with a mask.
- **Poly1305 on NEON** (arm64, a run of 16 blocks or more): eight blocks a step in four lanes of 26-bit limbs,
  lane *j* taking every fourth block, each step h' = (h + m)·r^8 + m'·r^4 with one carry for the eight blocks; the
  last step multiplies lane *j* by its own power, and the four lanes add up to h. The powers r^2 … r^8 are made at
  the first such run of a message, kept in the call's state and wiped with it; the stack the step used is wiped
  once a run. On x86-64 with AVX2 a run of 16 blocks and more goes four blocks side by side in limbs of 26 bits.
  Without a vector path (`SGCL_CRYPTO_PORTABLE`, x86-64 without AVX2) a run of 24 blocks and more goes four blocks
  a step, h' = (h + m1)·r^4 + m2·r^3 + m3·r^2 + m4·r in limbs of 44, 44 and 42 bits, the powers made for the
  run and the stack the run used wiped after it.
- **Seal** on arm64 is one pass from 512 bytes past the first batch: each step encrypts 512 bytes in NEON registers
  while the general registers run Poly1305 over the 512 bytes the step before wrote, three or four blocks between
  two double rounds, so the authenticator costs almost nothing on top of the cipher and reads what is still in
  the first level of the cache. Elsewhere, and below that length, seal encrypts in pieces of about 4 KB and runs
  Poly1305 over each piece while it is still in the first level of the cache.
- **Open** computes the tag over the whole ciphertext first (on NEON for a run of 16 blocks), compares it in
  constant time, and only then decrypts: a forgery costs the tag's pass and writes nothing.

On an Apple M2 Ultra under a load of 1 to 3 a seal costs about 0.21 µs at 64 bytes, 0.59 µs at 1 KiB, 0.88 µs at
1350 bytes, 7.2 µs at 16 KiB and 0.45 ms at 1 MiB (2.3 GB/s); an open 0.23 µs, 0.64 µs, 0.97 µs, 8.5 µs and 0.53 ms.
Of that, Poly1305 takes about 0.11 ns a byte on NEON and 5 ns a 16-byte block a block at a time, and ChaCha20 about
0.38 ns a byte from 16 KiB. [xchacha20_poly1305](../xchacha20_poly1305/README.md) adds one HChaCha20 to a message,
about 0.1 µs.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `key_size` | `32` | the bytes of a key, `static constexpr size_t` |
| `nonce_size` | `12` | the bytes of a nonce, `static constexpr size_t` |
| `tag_size` | `16` | the bytes of a tag, `static constexpr size_t` |
| `overhead` | `16` | what seal adds to the plaintext, `static constexpr size_t` |
| `max_plaintext_size` | `((uint64_t(1) << 32) - 1) * 64` | the longest plaintext under one nonce: the block counter is 32 bits and block 0 is the Poly1305 key, `static constexpr uint64_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](chacha20_poly1305.md) | takes the key, or another object's over |
| `(destructor)` | overwrites the key with zeros |
| [operator=](operator_assign.md) | takes another object's key over |
| [from_key](from_key.md) | takes a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a copy of the key, made on purpose |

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
    // RFC 8439 §2.8.2: its key, nonce and additional data, the first words of its text;
    // the first 20 bytes of the ciphertext are the RFC's
    vector<byte> key =
        encoding::hex::decode("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    vector<byte> nonce = encoding::hex::decode("070000004041424344454647");
    vector<byte> aad = encoding::hex::decode("50515253c0c1c2c3c4c5c6c7");
    string text = "Ladies and Gentlemen";

    crypto::chacha20_poly1305 aead(key);
    auto sealed = aead.seal(nonce, text.as_span(), aad);
    println("{}", encoding::hex::encode(sealed));
    auto opened = aead.open(nonce, sealed, aad);
    println("{}", string(opened));
}
```

Output:

```text
d31a8d34648e60db7b86afbc53ef7ec2a4aded51e139d222c27617a282d78e210b635057
Ladies and Gentlemen
```

## See also

- [mixin::aead](../mixin/aead/README.md): seal and open, the contract, in place
- [xchacha20_poly1305](../xchacha20_poly1305/README.md): the same with a nonce of 24 bytes, random
- [nonce_counter](../nonce_counter/README.md): the nonces of one key
- [aes_gcm](../aes_gcm/README.md): the other AEAD
- [chacha20](../chacha20/README.md): the stream cipher alone
- [family::aead](../family/aead.md): the AEADs, and a function over any of them
- [The module](../README.md)
