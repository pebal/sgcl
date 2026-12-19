[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::aes_ccm

```cpp
#include <sgcl/crypto/ccm.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class aes_ccm
    : public mixin::aead<aes_ccm> {
    public:
        using families = sgcl::families<family::aead>;
    };
}
```

`sgcl::crypto::aes_ccm` is AES-CCM of [RFC 3610](https://www.rfc-editor.org/rfc/rfc3610) and SP 800-38C: counter mode
for secrecy and CBC-MAC for integrity under one AES key of 128, 192 or 256 bits. It is the AEAD of the small radios
and of what speaks to them: Bluetooth LE (a nonce of 13 bytes, a tag of 4), Matter and Thread (13 and 16), Zigbee and
IEEE 802.15.4, TLS's CCM suites (12 and 16, and 8 for CCM_8), WPA2's CCMP. The interface is the module's AEAD,
[mixin::aead](../mixin/aead/README.md): `seal`, `open`, `seal_to`, `open_to`. Go has none in its standard library.

Where [aes_gcm](../aes_gcm/README.md) fixes a nonce of 12 bytes and a tag of 16, CCM's protocols each choose theirs: the
tag's length is the object's ([(constructor)](aes_ccm.md), 16 by default), and the nonce is any of 7 to 13 bytes,
chosen per message.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **A nonce must never repeat under one key**: a repeat gives the XOR of the two plaintexts. A
  [nonce_counter](../nonce_counter/README.md) or the protocol's own packet counter makes them.
- **The nonce's length sets the longest message**: the rest of the 16-byte block, 15 - n bytes, holds the message's
  length, so a nonce of 13 bytes allows 65535 bytes, one of 12 allows 2^24 - 1, one of 7 more than any memory
  ([max_plaintext_size](max_plaintext_size.md)). A longer plaintext is `length_error`.
- **A tag of 4 to 16 bytes, even**: a short tag is what a radio can afford and is forged with a probability of
  2^-8t a try; a protocol limits the tries.
- **Open decrypts, then checks.** The tag is over the plaintext, so `open` decrypts first, compares the tag in
  constant time and, when it does not match, zeroes what it wrote and returns `errc::authentication`: nothing of a
  forgery is left in the output, and an open in place leaves zeros where the sealed data was.
- **The key lives in the object**: move-only, [clone](clone.md) for a copy, zeroed by its destructor and by a move
  out of it. One object seals and opens from any number of threads.
- **Constant time**: AES on AESE/AESMC on arm64 (AES-NI on x86-64), bitsliced elsewhere; the counter blocks run eight
  at a time in the same loop as the CBC-MAC's chain, which waits for each block before the next, so CCM costs about
  what the chain costs.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `min_nonce_size` | `7` | the shortest nonce, `static constexpr size_t` |
| `max_nonce_size` | `13` | the longest nonce, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](aes_ccm.md) | sets up the key and the tag's length, or takes another object's over |
| `(destructor)` | overwrites the round keys with zeros |
| [operator=](operator_assign.md) | takes another object's key over |
| [from_key](from_key.md) | sets up a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a copy of the key, made on purpose |
| [key_size](key_size.md) | 16, 24 or 32; 0 after a move |
| [tag_size](tag_size.md) | the tag's length, what seal adds |
| [max_plaintext_size](max_plaintext_size.md) | the longest plaintext under a nonce of a length (static) |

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
    // RFC 3610, packet vector 1: a nonce of 13 bytes, a tag of 8
    vector<byte> key = encoding::hex::decode("c0c1c2c3c4c5c6c7c8c9cacbcccdcecf").value();
    vector<byte> nonce = encoding::hex::decode("00000003020100a0a1a2a3a4a5").value();
    vector<byte> header = encoding::hex::decode("0001020304050607").value();
    vector<byte> payload = encoding::hex::decode("08090a0b0c0d0e0f101112131415161718191a1b1c1d1e").value();
    crypto::aes_ccm ccm(key, 8);
    auto sealed = ccm.seal(nonce, payload, header);
    println(encoding::hex::encode(sealed));

    auto opened = ccm.open(nonce, sealed, header);
    println("{}", opened.value() == payload);
    sealed[3] ^= byte(1);
    println("{}", ccm.open(nonce, sealed, header).error().message());
}
```

Output:

```text
588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0
true
message authentication failed
```

## See also

- [mixin::aead](../mixin/aead/README.md): seal and open, the contract, in place
- [aes_gcm](../aes_gcm/README.md): the AEAD of TLS, faster where the nonce and the tag may be GCM's
- [aes_cmac](../aes_cmac/README.md): the MAC of AES alone
- [nonce_counter](../nonce_counter/README.md): the nonces of one key
- [family::aead](../family/aead.md): the AEADs, and a function over any of them
- [The module](../README.md)
