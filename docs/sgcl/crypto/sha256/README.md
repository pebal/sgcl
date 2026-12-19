[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::sha256

```cpp
#include <sgcl/crypto/sha256.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class sha256
    : public hash::mixin::hasher<sha256> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };

    class sha224
    : public hash::mixin::hasher<sha224> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::crypto::sha256` is SHA-256 of FIPS 180-4, Go's `crypto/sha256`: the digest of TLS, of certificates, of code
signatures and of most of what signs or names anything by its contents today. `sha224` is SHA-224, the same
function from other initial values, cut to 28 bytes: its `digest_size` is 28 and its `value()` an `array<byte, 28>`,
and everything else is as for `sha256`. Both are written from FIPS 180-4; the tests hold them against the standard's
examples and against OpenSSL on random data of every length to 1024 and beyond, fed at once and in pieces.

Where Go's `sha256.New()` is a `hash.Hash` behind an interface and `Sum(b)` appends to a slice, a `sha256` is a plain
value with the shape of every hasher of the [hash module](../../hash/README.md): `update` takes bytes and text,
`value()` is the digest as an `array<byte, 32>` and the hasher goes on, and a copy is Go's `Clone`.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **The shape of a hasher** of the [hash module](../../hash/README.md): `update` takes bytes (`span<const byte>`, a
  `vector<byte>`, an `array<byte, N>`, a slice of bytes) and text (a `string`, a literal, a `std::string_view`, a C
  string), `value()` is the digest and ends nothing, `digest()` is the same bytes, `reset()` is as new, `of(data)`
  is the one-shot form, `copy_from(reader)` reads a stream to its end. A `crypto::sha256` declares
  [hash::family::hasher](../../hash/family/hasher.md) and goes wherever a function over any hasher takes one.
- **A copy is a branch**, Go's `Clone`: a common prefix hashed once, then two ways. A hasher is the eight chaining
  words, a block's buffer and the length, about 110 bytes, trivially copyable and nothing for the collector, so it
  lives anywhere a plain struct does.
- **A secret hashed here is left behind.** Nothing zeroes the hasher's state when it dies (its buffer holds the last
  bytes absorbed, its chaining words what they make of them), nor the copy that `value()`, `digest()` and `of` finish on
  the stack below the call, which holds the digest: [secure_zero](../secure_zero.md) over the hasher's bytes clears the
  first, and no public form clears the second. The module's forms that take a secret zero their own:
  [hmac](../hmac/README.md) its states (and on a fallback road the stack under its compressions),
  [hkdf](../hkdf/README.md) and [pbkdf2](../pbkdf2/README.md) their keyed states and every intermediate block,
  [kmac128](../kmac128/README.md) its states, a keyed [blake2b_512](../blake2b_512/README.md) or
  [blake3](../blake3/README.md) its state.
- **Not a MAC.** A digest of a secret and a message is open to length extension; a tag is [hmac\<sha256\>](../hmac/README.md).
  SHA-224 cut to 28 bytes is not much safer in that respect: it drops only 4 bytes.
- **Not for passwords**: a digest is fast by design, and a password needs a slow function ([argon2](../argon2/README.md),
  [scrypt](../scrypt/README.md), [pbkdf2](../pbkdf2/README.md)).
- **Hashing never fails and never waits**: `update`, `value`, `digest`, `reset` and `of` are `noexcept`; only the
  mixin's `copy_from` and `of_file` wait, for a stream or a file, and return its error. One object is one thread's at
  a time, as any value.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `32` (`28` for `sha224`) | the bytes of the digest, `static constexpr size_t` |
| `block_size` | `64` | the bytes of a block, what [hmac](../hmac/README.md) pads its key to, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](sha256.md) | a hasher of nothing yet |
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

Linear in the bytes hashed, one compression a block of 64. On arm64 the blocks go through the SHA-256 instructions of
ARMv8 (`SHA256H`, `SHA256H2`, `SHA256SU0`, `SHA256SU1`), four steps an instruction pair, the state in two registers.
The path is compiled for every little-endian arm64 target and chosen at run time from what the processor reports
(`hw.optional.arm.FEAT_SHA256` on macOS, `HWCAP_SHA2` on Linux) — at compile time, with no question asked, where the
target promises the feature, as the default target of macOS does. On x86-64 the blocks go through SHA-NI, or, on a
processor without it that has AVX2 and BMI2, the message schedule is made four words a vector and the steps rotate
with `RORX`. Elsewhere, and with `SGCL_CRYPTO_PORTABLE` defined, the compression is plain C++; the tests run every vector on both paths and hold the two against each other block by
block. A program is built with one setting of the macro throughout.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::hex::encode(crypto::sha256::of("abc")));

    // in pieces, the same digest
    crypto::sha256 h;
    h.update("a");
    h.update("bc");
    println(encoding::hex::encode(h.value()));

    println(encoding::hex::encode(crypto::sha224::of("abc")));
}
```

Output:

```text
ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7
```

## See also

- [sha512](../sha512/README.md), [sha3_256](../sha3_256/README.md), [sha1](../sha1/README.md): the other digests
- [hmac](../hmac/README.md): a tag under a key
- [hash_id](../hash_id.md): a digest chosen at run time
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the shape every hasher shares
- [hash::family::hasher](../../hash/family/hasher.md): the family they declare
- [The module](../README.md)
