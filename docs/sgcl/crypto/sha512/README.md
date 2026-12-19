[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::sha512

```cpp
#include <sgcl/crypto/sha512.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class sha512
    : public hash::mixin::hasher<sha512> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };

    class sha384
    : public hash::mixin::hasher<sha384> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };

    class sha512_256
    : public hash::mixin::hasher<sha512_256> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::crypto::sha512` is SHA-512 of FIPS 180-4, Go's `crypto/sha512`: the SHA-2 digest on words of 64 bits,
Ed25519's digest and a common choice for HMAC and PBKDF2. Two more stand beside it, the same function from other
initial values, cut: `sha384`, 48 bytes, TLS 1.3's `TLS_AES_256_GCM_SHA384` and P-384's digest, and `sha512_256`,
SHA-512/256, 32 bytes at SHA-512's speed. Being cut, neither is open to length extension. Their `digest_size` is 48
and 32 and their `value()` an `array<byte, 48>` and an `array<byte, 32>`; everything else is as for `sha512`. Written
from FIPS 180-4, tested against its examples and against OpenSSL.

The three have the shape of every hasher of the [hash module](../../hash/README.md), as [sha256](../sha256/README.md) has it:
`update` takes bytes and text, `value()` is the digest and the hasher goes on, and a copy is Go's `Clone`.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **The shape of a hasher** of the [hash module](../../hash/README.md), as [sha256](../sha256/README.md) has it: `update`,
  `value()`, `digest()`, `reset()`, `of`, `copy_from`. Each declares
  [hash::family::hasher](../../hash/family/hasher.md) and goes wherever a function over any hasher takes one.
- **A copy is a branch.** A hasher is about 210 bytes (eight words of 64 bits, a block of 128 bytes, the length),
  trivially copyable and nothing for the collector, so it lives anywhere a plain struct does.
- **A secret hashed here is left behind**, as [sha256](../sha256/README.md) says: neither the state nor the copy
  `value()` finishes on the stack is zeroed, and [secure_zero](../secure_zero.md) reaches only the first; the forms made
  for a secret are [hmac](../hmac/README.md), [hkdf](../hkdf/README.md) and [pbkdf2](../pbkdf2/README.md).
- **The length** is counted in bytes in 64 bits: up to 2^64 bytes a message, where the standard allows 2^128 bits.
- **Not a MAC** standing alone for `sha512` (a tag is [hmac_sha512](../hmac/README.md)), and **not for passwords**
  ([pbkdf2](../pbkdf2/README.md)).
- **Hashing never fails and never waits**: `update`, `value`, `digest`, `reset` and `of` are `noexcept`; only the
  mixin's `copy_from` and `of_file` wait, for a stream or a file, and return its error.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `64` (`48` for `sha384`, `32` for `sha512_256`) | the bytes of the digest, `static constexpr size_t` |
| `block_size` | `128` | the bytes of a block, what [hmac](../hmac/README.md) pads its key to, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](sha512.md) | a hasher of nothing yet |
| `(destructor)` | trivial: the state is not zeroed |

#### Hashing

| Function | Description |
|---|---|
| [update](update.md) | hashes bytes in |
| [value](value.md) | the digest of everything so far; the hasher goes on |
| [digest](digest.md) | the same bytes, under the name every hasher has |
| [reset](reset.md) | as new |

#### From hash::mixin::hasher

The forms every hasher has ([hash::mixin::hasher](../../hash/mixin/hasher/README.md)).

| Function | Description |
|---|---|
| [update](../../hash/mixin/hasher/update.md) | text (a `string`, a text slice, a literal, a C string, a `std::string_view`), a digest, a `span<byte>` |
| [of](../../hash/mixin/hasher/of.md) | the digest of data in one call (static) |
| [copy_from, async_copy_from](../../hash/mixin/hasher/copy_from.md) | a stream read to its end into the hasher |
| [of_file, async_of_file](../../hash/mixin/hasher/of_file.md) | the digest of a whole file, or the file's error (static) |

## Complexity

Linear in the bytes hashed, one compression a block of 128. SHA-512 is faster than SHA-256 per byte on a processor
with no SHA instructions (64-bit words, 128-byte blocks) and slower on one with both sets, as Apple silicon is; choose
by the protocol, not by speed.

On arm64 the blocks go through the SHA-512 instructions of ARMv8.2 (`SHA512H`, `SHA512H2`, `SHA512SU0`, `SHA512SU1`),
two steps an instruction pair, the state in five registers whose names rotate. The processor is asked for
`FEAT_SHA512` (`HWCAP_SHA512`), apart from SHA-3's feature: the architecture makes them two options. On x86-64 with
AVX2 and BMI2 the message schedule is made four words a vector and the steps rotate with `RORX`. Elsewhere, and with
`SGCL_CRYPTO_PORTABLE`, the compression is plain C++; both paths run every vector in the tests.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::hex::encode(crypto::sha512::of("abc")));
    println(encoding::hex::encode(crypto::sha384::of("abc")));
    println(encoding::hex::encode(crypto::sha512_256::of("abc")));
}
```

Output:

```text
ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f
cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7
53048e2681941ef99b2e29b76b4c7dabe4c2d0c634fc6d46e0e2f13107e7af23
```

## See also

- [sha256](../sha256/README.md), [sha3_256](../sha3_256/README.md): the other digests
- [hmac](../hmac/README.md): `hmac_sha512`, a tag under a key
- [hash_id](../hash_id.md): a digest chosen at run time
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the shape every hasher shares
- [hash::family::hasher](../../hash/family/hasher.md): the family they declare
- [The module](../README.md)
