[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::aes_cmac

```cpp
#include <sgcl/crypto/cmac.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class aes_cmac
    : public hash::mixin::hasher<aes_cmac> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::crypto::aes_cmac` is AES-CMAC of [RFC 4493](https://www.rfc-editor.org/rfc/rfc4493) and SP 800-38B: a tag of
16 bytes over a message under an AES key of 128, 192 or 256 bits, which only a holder of the key can make and check.
It is the MAC where AES is the only primitive at hand or the one a protocol names: LoRaWAN's and Bluetooth's message
integrity, IKEv2 and IPsec (AES-CMAC-96), Matter, the key derivations of SP 800-108 in counter mode, the MAC inside
EAX and SIV. CBC-MAC with a zero IV, whose last block is XORed with one of two subkeys derived from the key, so that
no message's tag says anything of a longer one's. Go's standard library has it only inside its FIPS module, not as
an API.

It has the shape of [hmac](../hmac/README.md), a hasher of the [hash module](../../hash/README.md) with a key: `update` takes
bytes and text, `value()` is the tag and the MAC goes on, [verify](verify.md) checks a received tag in constant time,
[of](of.md)`(data, key)` is the one-shot form.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Check a tag with [verify](verify.md)**, never with `==`: it compares in constant time
  ([constant_time](../constant_time/README.md)). It takes the whole tag of 16 bytes; a protocol that sends a tag cut
  short (LoRaWAN's MIC of 4 bytes) compares the first bytes of [value](value.md) with
  [constant_time::equal](../constant_time/equal.md) itself.
- **A secret, so no copy.** The object holds the AES key schedule and the two subkeys in itself, with no allocation;
  it is move-only, [clone](clone.md) makes a second one under the same key at the same point of its message, a move
  leaves the object moved from zeroed (its `verify` is false for every tag), and the destructor zeroes the key with
  stores the compiler cannot drop. Keep it on the stack or in a `unique_ptr`.
- **A key from data** goes through [from_key](from_key.md) (`errc::invalid_key` for a wrong length); the
  constructor's `invalid_argument` is for a length written into the program.
- **Hashing never fails**: `update`, `value`, `digest`, `reset` and `verify` are `noexcept`; the mixin's
  `copy_from` waits for a stream and returns its error.
- **Constant time**: the chain runs on AESE/AESMC on arm64 (and AES-NI on x86-64) with the round keys in registers,
  bitsliced elsewhere; the subkeys are derived through masks. The choice of subkey depends on the message's length
  alone.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `16` | the bytes of the tag, `static constexpr size_t` |
| `block_size` | `16` | the block of AES, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](aes_cmac.md) | a MAC under a key; the move constructor |
| `(destructor)` | zeroes the key schedule, the subkeys and the chain |
| [operator=](operator_assign.md) | the move assignment |
| [from_key](from_key.md) | a MAC under a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a second MAC under the same key, at the same point of its message |
| [key_size](key_size.md) | 16, 24 or 32; 0 after a move |

#### Hashing

| Function | Description |
|---|---|
| [update](update.md) | takes bytes of the message in |
| [value](value.md) | the tag of the message so far; the MAC goes on |
| [digest](digest.md) | the same bytes, under the name every hasher has |
| [reset](reset.md) | the message dropped, the key kept |
| [verify](verify.md) | checks a received tag in constant time |
| [of](of.md) | the tag of data under a key in one call (static) |

#### From hash::mixin::hasher

The forms every hasher has ([hash::mixin::hasher](../../hash/mixin/hasher/README.md)).

| Function | Description |
|---|---|
| [update](../../hash/mixin/hasher/update.md) | text (a `string`, a text slice, a literal, a C string, a `std::string_view`), a digest, a `span<byte>` |
| [copy_from, async_copy_from](../../hash/mixin/hasher/copy_from.md) | a stream read to its end into the MAC |

## Complexity

Linear in the bytes of the message, one AES encryption a block of 16, one block after another (each waits for the
one before). The constructor sets up the key schedule and encrypts one block for the subkeys; `value()` encrypts
the last block on a copy of the chain.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 4493, example 2
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    vector<byte> message = encoding::hex::decode("6bc1bee22e409f96e93d7e117393172a").value();
    auto tag = crypto::aes_cmac::of(message, key);
    println(encoding::hex::encode(tag));

    crypto::aes_cmac mac(key);
    mac.update(message);
    println(mac.verify(tag) ? "authentic" : "forged");
}
```

Output:

```text
070a16b46b4d4144f79bdd9dd04a287c
authentic
```

## See also

- [hmac](../hmac/README.md): the MAC over a digest
- [aes_ccm](../aes_ccm/README.md): CBC-MAC and counter mode in one AEAD
- [constant_time](../constant_time/README.md): how `verify` compares
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the shape it shares
- [hash::family::hasher](../../hash/family/hasher.md): the family it declares
- [The module](../README.md)
