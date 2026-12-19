[sgcl](../../README.md) › [hash](../README.md) › family

# sgcl::hash::family

```cpp
#include <sgcl/hash/family.h>   // namespace sgcl::hash::family; or <sgcl/hash.h>

namespace sgcl::hash::family {
    struct hasher;            // digest_size, update(bytes), value(), digest(), reset()
    struct consistent_hash;   // add, remove, pick(key), pick(key, count), size, empty, nodes, clone
}
```

The families of hash say which classes of the library hash the same way: the checksums, hashes and digests that
take bytes in and give a result, here and in [crypto](../../crypto/README.md), and the consistent hashes that send
a key to one of a set of named nodes. A **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)): its tag is an empty type in `sgcl::hash::family`, and a
class says which families it belongs to in one line in its body:

`using families = sgcl::families<hash::family::hasher>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. Neither family implies another,
and neither has a value: both are **static**. A hasher is called per key or per block and a consistent hash per key, so
a function over any member takes the full class and calls the contract's members by name; the class's own method is the
one that runs, a static call, and nothing is made at the call.

A **provider**, [mixin::hasher](../mixin/hasher/README.md) ([the mixins of hash](../mixin/README.md)), is where the
hashers' shared code lives: the forms of `update` for text, `of`, the hash of data in one call, `copy_from`, a
stream read into the hasher, and `of_file`, the hash of a file, over the class's own `update` of bytes. A class
derives it and keeps the line that declares its family; the provider declares nothing, so a class may derive it
without being a member: [kmac128 and kmac256](../../crypto/kmac128/README.md) do, for those forms, and are no
hashers, since the length of their tag is chosen at run time. `consistent_hash` has no provider: its two members
compute each in a way of its own.

## The rules

- **One line declares.** A class lists every family of hash it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout (a consistent hash stays one
  word), and costs nothing at run time.
- **The static form.** A function over any hasher takes the full class: `req::declares<hash::family::hasher> auto&`
  where it updates one, `const req::declares<hash::family::hasher> auto&` where it reads `value()` or `digest()`,
  by value where it hashes on a copy of its own, and a template parameter,
  `template<class H> requires req::declares<H, hash::family::hasher>`, where it makes its own. A consistent hash is
  taken the same way, `const req::declares<hash::family::consistent_hash> auto&` to pick.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call.
- **No value.** Nothing in the library keeps a hasher whose type it does not know, and a value of the family would
  cost a short key more than its hash: an `update` of 16 bytes through a table is about a fifth slower than the
  static call, and a value could have no `of`, so a short key's one-shot would be a reset, an update and a digest
  through the table, five times the static `of`. Per buffer of some KiB the two are equal. A value comes with the
  first function of the library that keeps "any hasher" past a call; the members do not change for it.
- **A class of the program.** A class joins a family by the line and the contract's members, with or without the
  provider; every function of the form above takes it then as it takes the library's. A type the program cannot
  change joins through one specialization of `sgcl::family_traits<T>` with its `families` line.
- **A test** checks membership with `static_assert(req::declares<T, hash::family::hasher>)`, and its negation for a
  type outside the family: a class with the methods and no line, a class with the line and a member missing,
  [kmac256](../../crypto/kmac128/README.md), [shake128](../../crypto/shake256/README.md).

## Families

The tags of hash, each with its page: the contract as a table, the provider, the members, and the form a function
and a test take.

| Family | Header | Description |
|---|---|---|
| [consistent_hash](consistent_hash.md) | `family.h` | a key to one of a set of named nodes, moving as few keys as can be when the set changes: `rendezvous`, `ring` |
| [hasher](hasher.md) | `family.h` | bytes in, a result out: the 20 hashers of hash and 19 of crypto; the provider `mixin::hasher` |

## What each class declares

| Class | Declares |
|---|---|
| [adler32](../adler32/README.md), [crc](../crc/README.md), [crc32](../crc32/README.md), [crc32c](../crc32c/README.md), [crc64](../crc64/README.md), [crc64_iso](../crc64_iso/README.md) | `hasher` |
| [crypto::aes_cmac](../../crypto/aes_cmac/README.md), [crypto::hmac\<H\>](../../crypto/hmac/README.md), [crypto::md5](../../crypto/md5/README.md) | `hasher` |
| [crypto::blake2b_512, blake2b_384, blake2b_256, blake2s_256, blake2s_128](../../crypto/blake2b_512/README.md), [crypto::blake3](../../crypto/blake3/README.md) | `hasher` |
| [crypto::kmac128, kmac256](../../crypto/kmac128/README.md) | none: they derive `mixin::hasher` and are no hashers |
| [crypto::sha1](../../crypto/sha1/README.md), [crypto::sha224, sha256](../../crypto/sha256/README.md), [crypto::sha384, sha512, sha512_256](../../crypto/sha512/README.md) | `hasher` |
| [crypto::sha3_224, sha3_256, sha3_384, sha3_512](../../crypto/sha3_256/README.md) | `hasher` |
| [fnv32](../fnv32/README.md), [fnv32a](../fnv32a/README.md), [fnv64](../fnv64/README.md), [fnv64a](../fnv64a/README.md), [fnv128](../fnv128/README.md), [fnv128a](../fnv128a/README.md) | `hasher` |
| [maphash](../maphash/README.md), [murmur3_32](../murmur3_32/README.md), [murmur3_128](../murmur3_128/README.md), [siphash](../siphash/README.md) | `hasher` |
| [rendezvous](../rendezvous/README.md), [ring](../ring/README.md) | `consistent_hash` |
| [xxh32](../xxh32/README.md), [xxh64](../xxh64/README.md), [xxh3_64](../xxh3_64/README.md), [xxh3_128](../xxh3_128/README.md) | `hasher` |

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of hash](../mixin/README.md): the provider of the hashers
- [sgcl::hash](../README.md)
- `tests/hash/families.cpp`: every member, the families both ways, every operation through the family's form
