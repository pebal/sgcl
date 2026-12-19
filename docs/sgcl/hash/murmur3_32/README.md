[sgcl](../../README.md) › [hash](../README.md)

# sgcl::hash::murmur3_32

```cpp
#include <sgcl/hash/murmur3.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    // MurmurHash3 x86_32, with a seed
    class murmur3_32
    : public mixin::hasher<murmur3_32> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::hash::murmur3_32` is MurmurHash3 x86_32 of Austin Appleby's SMHasher, with a seed of 32 bits: the 32-bit variant that Guava's `murmur3_32_fixed`, Kafka's default partitioner (of the key's bytes) and the
routing of Elasticsearch compute, and what a Bloom filter or a partitioner written against them must give. Its
values are the reference's, and SMHasher's verification of them is 0xB0F57EE3. Go's standard library has no
MurmurHash3. A new design that only needs a fast hash whose values are fixed takes
[xxh3_64](../xxh3_64/README.md); [murmur3_128](../murmur3_128/README.md) is the 128-bit variant.

It is not a defence against keys chosen by an adversary: seeds do not stop multicollisions of MurmurHash3, so a
table keyed by what a client sends takes [maphash](../maphash/README.md) or [siphash](../siphash/README.md).

## Rules

- **The seed** is a `uint32_t`, 0 unless given: `murmur3_32(seed)`, `murmur3_32::of(data, seed)`.
- **`value()` ends nothing**: the hasher mixes the tail and the length into a copy and goes on.
- **`digest()` is big-endian**, `value()` the most significant byte first, as every digest of the module.
- **`reset()` keeps the seed**: the hasher is as it was made.
- **24 bytes**: the state, the seed, the length and up to a block of 4 bytes not yet whole. A plain value,
  trivially copyable, nothing for the collector, so a copy is a branch.
- **No `resume` and no `combine`**: the state is not the value, and two pieces have no algebra that joins them.
- **Nothing fails** but `copy_from` and `of_file`, which read a stream and a file and return its error.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `4` | the size of [digest](digest.md) in bytes; `static constexpr size_t` |
| `block_size` | `4` | a block, the bytes the algorithm takes at a time; `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](murmur3_32.md) | a hasher of no bytes yet, with a seed or without |

#### Modifiers

| Function | Description |
|---|---|
| [update](update.md) | hashes bytes |
| [reset](reset.md) | puts the hasher back as it was made, with its seed |

#### Observers

| Function | Description |
|---|---|
| [value](value.md) | the hash of the bytes so far |
| [digest](digest.md) | the hash as bytes, the most significant first |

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
    println("{:08x}", hash::murmur3_32::of(""));
    println("{:08x}", hash::murmur3_32::of("hello"));
    println("{:08x}", hash::murmur3_32::of("hello", 42));

    // in pieces, the same value
    hash::murmur3_32 h(42);
    h.update("hel");
    h.update("lo");
    println("{:08x}", h.value());
}
```

Output:

```text
00000000
248bfa47
e2dbd2e1
e2dbd2e1
```

## See also

- [murmur3_128](../murmur3_128/README.md): the other variant
- [xxh3_64](../xxh3_64/README.md), [xxh3_128](../xxh3_128/README.md): faster hashes whose values are fixed
- [mixin::hasher](../mixin/hasher/README.md): the shape every hasher shares
- [family::hasher](../family/hasher.md): the family it declares
- [sgcl::hash](../README.md)
