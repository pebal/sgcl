[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::kmac128

```cpp
#include <sgcl/crypto/sha3.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class kmac128
    : public hash::mixin::hasher<kmac128> {   // no families line: no hash::family::hasher
    };

    class kmac256
    : public hash::mixin::hasher<kmac256> {   // no families line: no hash::family::hasher
    };
}
```

`sgcl::crypto::kmac128` is KMAC128 of [SP 800-185](https://csrc.nist.gov/pubs/sp/800/185/final): a MAC on
[cSHAKE128](../cshake128/README.md) under a key of any length, with a tag of any length (32 bytes by default) and a
customization string that separates its uses. It is the MAC of SHA-3 the way [hmac](../hmac/README.md) is SHA-2's,
without HMAC's two passes: the key is absorbed once, and the tag is read from the same sponge. NIST's key derivations
(SP 800-56C, SP 800-108) name it. `kmac256` is KMAC256, on cSHAKE256, 64 bytes by default. Go's standard library has
it only inside its FIPS module.

The tag's length is part of the input (SP 800-185 binds it in), so a tag of 16 bytes is not the first half of one of
32: the length is the object's, given to the [constructor](kmac128.md), and the tag a `vector<byte>` of it.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Check a tag with [verify](verify.md)**, never with `==`: it compares in constant time, and a tag of another length
  than [tag_size](tag_size.md) is false.
- **A key of any length**; SP 800-185 asks for at least the security strength, 16 bytes for KMAC128 and 32 for
  KMAC256.
- **A secret, so no copy.** The object holds the sponge after the key (where every message starts) and the running
  one, the key's equivalent: it is move-only, [clone](clone.md) makes a second one at the same point of its message, a
  move leaves the object moved from zeroed and its `tag_size()` 0, and the destructor zeroes both states. Keep it on
  the stack or in a `unique_ptr`.
- **The forms of a hasher, not the family.** `update` takes bytes and text, `value()` is the tag and the MAC goes
  on, `reset()` drops the message and keeps the key, `copy_from(reader)` reads a stream into it: the text forms of
  `update` and `copy_from` are the provider's, [hash::mixin::hasher](../../hash/mixin/hasher/README.md). A KMAC is
  no member of [hash::family::hasher](../../hash/family/hasher.md), as a [SHAKE](../shake256/README.md) is not: the
  length of its tag is chosen at run time, so it has no `digest_size`, its `value()` is a `vector<byte>` and it has
  no default constructor. `req::declares<kmac256, hash::family::hasher>` is false, and a function over any hasher
  does not take it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](kmac128.md) | a MAC under a key, of a tag's length, under a customization; the move constructor |
| `(destructor)` | zeroes both states |
| [operator=](operator_assign.md) | the move assignment |
| [clone](clone.md) | a second MAC under the same key, at the same point of its message |
| [tag_size](tag_size.md) | the tag's length in bytes; 0 after a move |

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

Linear in the bytes of the message, one permutation a block of the rate, on the SHA-3 instructions of ARMv8.2 where
the processor has them. The constructor absorbs the customization's and the key's blocks once; `value()` pads a copy
and reads the tag.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // SP 800-185's KMAC sample #2
    vector<byte> key = encoding::hex::decode(
        "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f").value();
    vector<byte> data = encoding::hex::decode("00010203").value();
    auto tag = crypto::kmac128::of(data, key, 32, string("My Tagged Application").as_span());
    println(encoding::hex::encode(tag));

    crypto::kmac128 mac(key, 32, string("My Tagged Application").as_span());
    mac.update(data);
    println(mac.verify(tag) ? "authentic" : "forged");
}
```

Output:

```text
3b1fba963cd8b0b59e8c1a6d71888b7143651af8ba0a7070c0979e2811324aa5
authentic
```

## See also

- [cshake128](../cshake128/README.md): the XOF it is built on
- [hmac](../hmac/README.md): the MAC over SHA-2
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the shape it shares
- [hash::family::hasher](../../hash/family/hasher.md): the family it is no member of
- [The module](../README.md)
