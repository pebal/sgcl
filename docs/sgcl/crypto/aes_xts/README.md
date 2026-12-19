[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::aes_xts

```cpp
#include <sgcl/crypto/xts.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class aes_xts;
}
```

`sgcl::crypto::aes_xts` is AES-XTS of IEEE 1619 and SP 800-38E, Go's `golang.org/x/crypto/xts`: the encryption of
disks and of files read and written at random. A data unit — a sector, a block of a file — is encrypted under its
number to as many bytes as it had, so the ciphertext takes the plaintext's place and any unit is read or written
without the others: FileVault, BitLocker, dm-crypt and VeraCrypt encrypt their volumes so. Each block is XORed with
the encryption of the unit's tweak, times x once more for each block, before and after AES; a last block that is not
whole steals the end of the one before it (ciphertext stealing), so a unit is any length of 16 bytes or more.

The key is one buffer of two AES keys, the data's first and the tweak's second: 32 bytes for AES-128, 48 for
AES-192, 64 for AES-256, as OpenSSL, dm-crypt and Go take it. Where Go's `xts.NewCipher(aes.NewCipher, key)` takes
the block cipher and whole blocks only, here the type is AES's and the stealing is there.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Not authenticated.** Whoever can write the disk can put back an older ciphertext of a unit, or change a block
  into noise that decrypts to other noise, unnoticed. What XTS gives is that the same plaintext in two places, or
  in one place twice, encrypts to unrelated bytes, block by block, without any byte of room for a tag or a nonce.
  Where integrity matters, a unit gets a MAC or an AEAD with a stored nonce.
- **A unit is the call**: 16 bytes up to 2^20 blocks (`max_unit_size`, IEEE 1619-2018 §5.1); the same unit must be
  given the same number to decrypt. A sector's number is the tweak little-endian in 16 bytes (dm-crypt's `plain64`,
  Go's `sectorNum`); a format with a tweak of its own gives the 16 bytes ([encrypt_to](encrypt_to.md)).
- **Two different keys.** Two equal halves are refused, as SP 800-38E asks (OpenSSL refuses them too): the
  constructor throws `invalid_argument`, [from_key](from_key.md) gives `errc::invalid_key`.
- **The key lives in the object**: move-only, [clone](clone.md) for a copy, zeroed by its destructor and by a move
  out of it. One object encrypts and decrypts from any number of threads.
- **Constant time**: eight blocks through AESE/AESMC (AESD/AESIMC to decrypt) on arm64, AES-NI on x86-64, the tweaks
  doubled through masks on the integer unit; bitsliced AES four blocks at a time elsewhere.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `block_size` | `16` | the block of AES, the shortest unit, `static constexpr size_t` |
| `max_unit_size` | `size_t(1) << 24` | the longest unit, 2^20 blocks, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](aes_xts.md) | sets up the two keys, or takes another object's over |
| `(destructor)` | overwrites the round keys with zeros |
| [operator=](operator_assign.md) | takes another object's keys over |
| [from_key](from_key.md) | sets up a key that came with data, into an `expected` (static) |
| [clone](clone.md) | a copy of the keys, made on purpose |
| [key_size](key_size.md) | 32, 48 or 64; 0 after a move |

#### Encryption

| Function | Description |
|---|---|
| [encrypt](encrypt.md) | a unit encrypted under its sector's number, into a new vector |
| [decrypt](decrypt.md) | a unit decrypted under its sector's number, into a new vector |
| [encrypt_to](encrypt_to.md) | the same into the caller's buffer, in place too; under a tweak of 16 bytes |
| [decrypt_to](decrypt_to.md) | the same into the caller's buffer, in place too; under a tweak of 16 bytes |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a "disk" of four sectors of 512 bytes, each encrypted in place under its number
    crypto::aes_xts xts(crypto::random::bytes(64));
    vector<byte> disk(4 * 512, byte('x'));
    for (size_t sector : range(4)) {
        span<byte> s(disk.data() + 512 * sector, 512);
        xts.encrypt_to(s, s, sector);
    }
    // the same bytes in every sector, unrelated ciphertexts
    println("{}", disk.as_slice(0, 16) == disk.as_slice(512, 16));

    // sector 2 read alone
    span<byte> two(disk.data() + 1024, 512);
    xts.decrypt_to(two, two, 2);
    println("{}", string(reinterpret_cast<const char*>(two.data()), 8));
}
```

Output:

```text
false
xxxxxxxx
```

## See also

- [aes_ctr](../aes_ctr/README.md): random access into a stream, with a counter
- [aes_gcm](../aes_gcm/README.md): when there is room for a nonce and a tag
- [The module](../README.md)
