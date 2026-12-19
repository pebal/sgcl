[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::md5

```cpp
#include <sgcl/crypto/md5.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class md5
    : public hash::mixin::hasher<md5> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::crypto::md5` is MD5 of RFC 1321, Go's `crypto/md5`: a digest of 16 bytes. **It is not a hash for security.**
Collisions have been found since 2004 and are now made in seconds on a laptop; a forged certificate was signed with
one in 2008. MD5 is kept for what still names it and needs no resistance to an attacker: S3's `Content-MD5` and the
ETags of objects uploaded whole, checksums against accidental change in transfer or on disk, the digests of formats
and protocols of the past (APOP, HTTP Digest of old servers, CRAM-MD5 and HMAC-MD5). Anything an attacker could
prepare takes [sha256](../sha256/README.md) or [blake3](../blake3/README.md).

It has the shape of every hasher of the [hash module](../../hash/README.md), as [sha256](../sha256/README.md) has it: `update`
takes bytes and text, `value()` is the digest as an `array<byte, 16>` and the hasher goes on, and a copy is Go's
`Clone`.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Not for security**: not for signatures, certificates, passwords, the integrity of data an attacker could change,
  or the names of objects an attacker could choose. [hash_id](../hash_id.md) does not name it, so no signature, OAEP
  or key derivation of data can be made to take it.
- **The shape of a hasher** of the [hash module](../../hash/README.md): a `crypto::md5` declares
  [hash::family::hasher](../../hash/family/hasher.md) and goes wherever a function over any hasher takes one, and [hmac](../hmac/README.md) takes it (`hmac<md5>`, what CRAM-MD5 and RADIUS
  compute; HMAC-MD5 rests on another property than collisions and is not broken by them).
- **A copy is a branch.** A hasher is the four chaining words, a block's buffer and the length, about 90 bytes,
  trivially copyable and nothing for the collector, so it lives anywhere a plain struct does.
- **A secret hashed here is left behind**, as [sha256](../sha256/README.md) says: neither the state nor the copy
  `value()` finishes on the stack is zeroed, and [secure_zero](../secure_zero.md) reaches only the first; the forms made
  for a secret are [hmac](../hmac/README.md), [hkdf](../hkdf/README.md) and [pbkdf2](../pbkdf2/README.md).
- **Hashing never fails and never waits**: `update`, `value`, `digest`, `reset` and `of` are `noexcept`; only the
  mixin's `copy_from` and `of_file` wait, for a stream or a file, and return its error.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `16` | the bytes of the digest, `static constexpr size_t` |
| `block_size` | `64` | the bytes of a block, what [hmac](../hmac/README.md) pads its key to, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](md5.md) | a hasher of nothing yet |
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

Linear in the bytes hashed, one compression a block of 64. No processor has an instruction for MD5: one path in
plain C++ on every target, its 64 steps unrolled when compiled, the four functions written so that their halves do
not wait for each other.

## Example

The program prints the `Content-MD5` header S3 checks an upload against: the digest in base64.

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string body = "hello, world\n";
    println("Content-MD5: {}", encoding::base64::standard.encode(crypto::md5::of(body)));
    println("ETag: \"{}\"", encoding::hex::encode(crypto::md5::of(body)));
}
```

Output:

```text
Content-MD5: IsNoOwlBNsM5g5GucbIPBA==
ETag: "22c3683b094136c3398391ae71b20f04"
```

## See also

- [sha256](../sha256/README.md), [blake3](../blake3/README.md): the digests where an attacker could choose the data
- [sha1](../sha1/README.md): the other digest kept for what names it
- [hmac](../hmac/README.md): HMAC-MD5
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the shape every hasher shares
- [hash::family::hasher](../../hash/family/hasher.md): the family it declares
- [The module](../README.md)
