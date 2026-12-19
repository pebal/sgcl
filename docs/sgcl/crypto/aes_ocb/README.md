[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::aes_ocb

```cpp
#include <sgcl/crypto/ocb.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class aes_ocb
    : public mixin::aead<aes_ocb> {
    public:
        using families = sgcl::families<family::aead>;
    };
}
```

`sgcl::crypto::aes_ocb` is AES-OCB of [RFC 7253](https://www.rfc-editor.org/rfc/rfc7253): one AES call per block gives
both secrecy and integrity, the blocks independent of each other, so OCB runs about as fast as AES in counter mode
alone. It is the AEAD that OpenPGP (RFC 9580, [openpgp](../openpgp.md)) requires of every implementation and its
default for messages and protected keys. A key of 128, 192 or 256 bits; a nonce of 1 to 15 bytes, chosen per message
(12 is the usual length, OpenPGP's is 15); a tag of 16 bytes by default, or 12 or 8 (the RFC's TAGLEN of 128, 96 and
64), the object's choice. The interface is the module's AEAD, [mixin::aead](../mixin/aead/README.md): `seal`, `open`,
`seal_to`, `open_to`. The OCB patents were released and have lapsed. Go has no OCB in its standard library;
OpenSSL's is `EVP_aes_128_ocb`.

Written from RFC 7253, it is tested against the RFC's Appendix A (the sixteen tuples, the one of 96-bit tags, the
iterated test of every key and tag length) and against OpenSSL's OCB on every key length, nonces of 1 to 15 bytes and
the three tag lengths.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A nonce must never repeat under one key**: a repeat gives away the XOR of the two plaintexts' blocks and lets a
  forger make tags. A [nonce_counter](../nonce_counter/README.md) or the protocol's own counter makes them; OpenPGP
  derives a nonce per chunk from a random one per message.
- **Open decrypts, then checks.** The tag is over the plaintext's checksum, so `open` decrypts first, compares the
  tag in constant time and, when it does not match, zeroes what it wrote and returns `errc::authentication`: nothing of
  a forgery is left in the output, and an open in place leaves zeros where the sealed data was.
- **A tag of 16, 12 or 8 bytes**: a shorter tag is forged with a probability of 2^-8t a try; a protocol limits the
  tries.
- **At most 2^36 − 1 bytes** of plaintext under one nonce, and as much additional data: 2^32 − 1 whole blocks and a
  partial one, what the key's table of offsets covers (`max_plaintext_size`, `max_aad_size`). A longer plaintext is
  `length_error` from `seal`; sealed data longer than it does not open.
- **The key lives in the object**: the AES round keys, both ways, and the table of offsets, 1792 bytes in all, with no
  allocation. Move-only, [clone](clone.md) for a copy, zeroed by its destructor and by a move out of it. One object
  seals and opens from any number of threads.
- **Constant time.** Nothing branches on a key or on data; which table entry a block's offset takes depends on the
  block's index alone, which is public.

## How it works

When the key is set up: L_* = E(0), L_$ = 2·L_* and L_i = 2^(i+1)·L_$ in GF(2^128), 34 values of 16 bytes kept in the
object, which serve every block index below 2^32. Per message: one AES call for the nonce (Ktop) and a shift of its
"stretch" give the first offset; block i's offset is the previous one XORed with L_ntz(i), its ciphertext E(P_i ⊕
offset) ⊕ offset, and the checksum is the XOR of the plaintext blocks. The additional data is hashed the same way, one
AES call a block. The tag is one AES call more. So a message costs one AES call per block of plaintext and of
additional data, and two more; nothing is allocated.

On arm64 eight blocks go through the AES rounds together (AESE/AESMC, the offsets XORed on the vector unit beside
them), on x86-64 the same with AES-NI, elsewhere and under `SGCL_CRYPTO_PORTABLE` four at a time through the bitsliced
cipher. A message of at most one block with additional data of at most one block takes two AES latencies to seal and
three to open: Ktop beside the data's block, then the block beside the tag. Against [aes_gcm](../aes_gcm/README.md),
OCB is faster from about a kilobyte up; on messages of a block or two GCM, which waits for one AES latency, is the
quicker.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `min_nonce_size` | `1` | the shortest nonce, `static constexpr size_t` |
| `max_nonce_size` | `15` | the longest nonce, `static constexpr size_t` |
| `nonce_size` | `12` | the usual nonce's length (any of 1 to 15 is taken), `static constexpr size_t` |
| `max_plaintext_size` | `(uint64_t(1) << 36) - 1` | the longest plaintext under one nonce, `static constexpr uint64_t` |
| `max_aad_size` | `(uint64_t(1) << 36) - 1` | the longest additional data, `static constexpr uint64_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](aes_ocb.md) | sets up the key and the tag's length, or takes another object's over |
| `(destructor)` | overwrites the round keys and the table of offsets with zeros |
| [operator=](operator_assign.md) | takes another object's key over |
| [from_key](from_key.md) | sets up a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a copy of the key, made on purpose |
| [key_size](key_size.md) | 16, 24 or 32; 0 after a move |
| [tag_size](tag_size.md) | the tag's length, what seal adds |

#### From crypto::mixin::aead

The calls every AEAD of the module shares ([mixin::aead](../mixin/aead/README.md)).

| Function | Description |
|---|---|
| [seal](../mixin/aead/seal.md) | encrypts and authenticates into a new vector: the ciphertext and the tag |
| [open](../mixin/aead/open.md) | checks the tag and decrypts into a new vector, or `errc::authentication` |
| [seal_to](../mixin/aead/seal_to.md) | encrypts and authenticates into the caller's buffer, in place too |
| [open_to](../mixin/aead/open_to.md) | checks the tag and decrypts into the caller's buffer, in place too |

## Complexity

Seal and open: linear in the plaintext and the additional data, one AES call per block of each and two more.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 7253 Appendix A: the key, the nonce ...01 and eight bytes as both plaintext and header
    vector<byte> key = encoding::hex::decode("000102030405060708090a0b0c0d0e0f").value();
    vector<byte> nonce = encoding::hex::decode("bbaa99887766554433221101").value();
    vector<byte> data = encoding::hex::decode("0001020304050607").value();
    crypto::aes_ocb ocb(key);
    auto sealed = ocb.seal(nonce, data, data);
    println("{}", encoding::hex::encode(sealed));

    auto opened = ocb.open(nonce, sealed, data);
    println("{}", opened.value() == data);
    sealed[3] ^= byte(1);
    println("{}", ocb.open(nonce, sealed, data).error().message());
}
```

Output:

```text
6820b3657b6f615a5725bda0d3b4eb3a257c9af1f8f03009
true
message authentication failed
```

## See also

- [mixin::aead](../mixin/aead/README.md): seal and open, the contract, in place
- [aes_gcm](../aes_gcm/README.md): the AEAD of TLS, quicker on the shortest messages
- [openpgp](../openpgp.md): the format that asks for OCB
- [nonce_counter](../nonce_counter/README.md): the nonces of one key
- [family::aead](../family/aead.md): the AEADs, and a function over any of them
- [The module](../README.md)
