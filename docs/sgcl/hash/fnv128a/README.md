[sgcl](../../README.md) › [hash](../README.md)

# sgcl::hash::fnv128a

```cpp
#include <sgcl/hash/fnv.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    // FNV-1a, 128 bits
    class fnv128a
    : public mixin::hasher<fnv128a> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::hash::fnv128a` is FNV-1a of 128 bits, a hash of Fowler, Noll and Vo
([draft-eastlake-fnv](https://datatracker.ietf.org/doc/draft-eastlake-fnv/)): a start value, the offset basis, and
for every byte a multiplication by a prime and an XOR of the byte. FNV-1 multiplies first and FNV-1a XORs first.
Go's `fnv.New128a()`.

FNV is taken today to agree with values somebody already computed, and then the variant and the width are not a
choice, so all six are here, as Go has them: this one and [fnv32](../fnv32/README.md), [fnv32a](../fnv32a/README.md),
[fnv64](../fnv64/README.md), [fnv64a](../fnv64a/README.md), [fnv128](../fnv128/README.md). Each has the shape of every hasher
([mixin::hasher](../mixin/hasher/README.md)), and [resume](resume.md), which goes on from a value saved earlier.
Something new that only needs a hash whose values do not change takes [xxh3_64](../xxh3_64/README.md).

## Rules

- **Sixteen bytes, the value.** The hasher holds it and nothing more: a plain value, trivially copyable, nothing
  for the collector. A copy is a branch.
- **The state is the value.** `resume(v)` goes on from a value saved earlier, as [crc32](../crc32/README.md) and
  [adler32](../adler32/README.md) do (Go does it through `UnmarshalBinary`). There is no `combine`: the value after A says
  nothing that would let the hash of B be joined to it.
- **`value()` ends nothing**: `update` goes on after it. The value of nothing is the offset basis,
  `0x6c62272e07bb014262b821756295c58d`.
- **The value is sixteen bytes**, the most significant first, and `digest()` is the same: there is no 128-bit
  integer type to hand back, and the bytes are the form the result is written in anyway.
- **No seed.** `fnv128a::of(data, v)` does not compile; a value to go on from goes to `resume`.
- **Nothing fails** but `copy_from` and `of_file`, which read a stream and a file and return its error.

### From code written for Go

| With Go | With sgcl::hash |
|---|---|
| `fnv.New128a()` | `hash::fnv128a h;` |
| `h.Write(p)`, then `h.Sum(nil)` | `h.update(p)`, then `h.value()`; in one call `fnv128a::of(p)`: the same sixteen bytes |
| `UnmarshalBinary` of a state saved earlier | `fnv128a::resume(v)`, from the value, which is the whole state |

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `16` | the size of [digest](digest.md) in bytes, Go's `Size()`; `static constexpr size_t` |
| `block_size` | `1` | FNV takes the bytes one at a time, Go's `BlockSize()`; `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](fnv128a.md) | a hasher of no bytes yet |
| [resume](resume.md) | a hasher going on from a value saved earlier (static) |

#### Modifiers

| Function | Description |
|---|---|
| [update](update.md) | hashes bytes |
| [reset](reset.md) | puts the hasher back as it was made |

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
| [of](../mixin/hasher/of.md) | the hash of bytes or a text in one call (static) |
| [of_file, async_of_file](../mixin/hasher/of_file.md) | the hash of a whole file (static) |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", encoding::hex::encode(hash::fnv128a::of("foobar")));

    // in pieces, as the bytes come
    hash::fnv128a h;
    h.update("foo");
    auto saved = h.value();
    h.update("bar");
    println("{}", encoding::hex::encode(h.value()));

    // going on from a value saved earlier
    auto more = hash::fnv128a::resume(saved);
    more.update("bar");
    println("{}", more.value() == h.value());
}
```

Output:

```text
343e1662793c64bf6f0d3597ba446f18
343e1662793c64bf6f0d3597ba446f18
true
```

## See also

- [xxh3_64](../xxh3_64/README.md): a fast hash with fixed values, for anything new
- [mixin::hasher](../mixin/hasher/README.md): the shape every hasher shares
- [family::hasher](../family/hasher.md): the family it declares
- [sgcl::hash](../README.md)
