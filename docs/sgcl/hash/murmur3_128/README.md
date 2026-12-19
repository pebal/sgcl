[sgcl](../../README.md) › [hash](../README.md)

# sgcl::hash::murmur3_128

```cpp
#include <sgcl/hash/murmur3.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    // MurmurHash3 x64_128, with a seed
    class murmur3_128
    : public mixin::hasher<murmur3_128> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::hash::murmur3_128` is MurmurHash3 x64_128 of Austin Appleby's SMHasher, with a seed of 32 bits: the 128-bit variant whose first half is Cassandra's token of a partition key (`Murmur3Partitioner`), and whose
two halves Spark's and Guava's Bloom filters and Guava's `murmur3_128` take. Its values are the reference's
(SMHasher's verification 0x6384BA69), and those of libavutil's `av_murmur3`. Go's standard library has no MurmurHash3.
The value is the two halves as the reference leaves them, h1 and h2: MurmurHash3's 128 bits are no one number
that its users agree on, and [digest](digest.md) is the reference's 16 bytes, h1 and h2 each little-endian, what
Guava's `asBytes` and Python's `mmh3.hash_bytes` give. [murmur3_32](../murmur3_32/README.md) is the 32-bit variant.

It is not a defence against keys chosen by an adversary: seeds do not stop multicollisions of MurmurHash3, so a
table keyed by what a client sends takes [maphash](../maphash/README.md) or [siphash](../siphash/README.md).

## Rules

- **The seed** is a `uint32_t`, 0 unless given: `murmur3_128(seed)`, `murmur3_128::of(data, seed)`, both halves started from it.
- **`value()` ends nothing**: the hasher mixes the tail and the length into a copy and goes on.
- **`digest()` is the reference's bytes**, h1 then h2, each little-endian: the one hasher of the module whose digest is
  not its value big-endian, since no big-endian form of it exists anywhere.
- **`reset()` keeps the seed**: the hasher is as it was made.
- **48 bytes**: the state, the seed, the length and up to a block of 16 bytes not yet whole. A plain value,
  trivially copyable, nothing for the collector, so a copy is a branch.
- **No `resume` and no `combine`**: the state is not the value, and two pieces have no algebra that joins them.
- **Nothing fails** but `copy_from` and `of_file`, which read a stream and a file and return its error.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `16` | the size of [digest](digest.md) in bytes; `static constexpr size_t` |
| `block_size` | `16` | a block, the bytes the algorithm takes at a time; `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](murmur3_128.md) | a hasher of no bytes yet, with a seed or without |

#### Modifiers

| Function | Description |
|---|---|
| [update](update.md) | hashes bytes |
| [reset](reset.md) | puts the hasher back as it was made, with its seed |

#### Observers

| Function | Description |
|---|---|
| [value](value.md) | the hash of the bytes so far, its two halves |
| [digest](digest.md) | the hash as bytes, the reference's |

#### From hash::mixin::hasher

The rest of the shape every hasher shares ([mixin::hasher](../mixin/hasher/README.md)).

| Function | Description |
|---|---|
| [update](../mixin/hasher/update.md) | hashes a text, a digest or a std::span of bytes |
| [copy_from, async_copy_from](../mixin/hasher/copy_from.md) | hashes a stream to its end |
| [of](../mixin/hasher/of.md) | the hash of bytes or a text in one call, with a seed or without (static) |
| [of_file, async_of_file](../mixin/hasher/of_file.md) | the hash of a whole file (static) |

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto [h1, h2] = hash::murmur3_128::of("hello");
    println("{:016x} {:016x}", h1, h2);
    println("{}", int64_t(h1));  // Cassandra's token of the key "hello"

    // in pieces, the same value
    hash::murmur3_128 h;
    h.update("hel");
    h.update("lo");
    println("{}", h.value() == hash::murmur3_128::of("hello"));
}
```

Output:

```text
cbd8a7b341bd9b02 5b1e906a48ae1d19
-3758069500696749310
true
```

## See also

- [murmur3_32](../murmur3_32/README.md): the other variant
- [xxh3_64](../xxh3_64/README.md), [xxh3_128](../xxh3_128/README.md): faster hashes whose values are fixed
- [mixin::hasher](../mixin/hasher/README.md): the shape every hasher shares
- [family::hasher](../family/hasher.md): the family it declares
- [sgcl::hash](../README.md)
