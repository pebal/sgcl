[sgcl](../README.md) › [hash](README.md)

# sgcl::hash::jump

```cpp
constexpr uint32_t jump(uint64_t key, uint32_t buckets) noexcept;    // (1)
uint32_t jump(string_view key, uint32_t buckets) noexcept;           // (2)
```

The bucket of `0` to `buckets - 1` the key goes to, by Lamping and Veach's jump consistent hash: no memory, about
ln n steps of a multiply and a division, and minimal movement — `buckets` grown to `buckets + 1` moves a share
1/(buckets + 1) of the keys, every one of them to the new bucket, and the rest stay. For buckets the program numbers
itself (shards, partitions, files) that grow and shrink at the end; nodes with names that come and go anywhere take
a [ring](ring/README.md) or a [rendezvous](rendezvous/README.md).

1. A key the program hashed itself, 64 bits ([xxh3_64](xxh3_64/README.md), [murmur3_128](murmur3_128/README.md)'s first half).
2. A key of text or bytes, hashed by XXH3-64.

No buckets give bucket 0.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key: a 64-bit hash, or a text hashed by XXH3-64; a string, a slice of one or a literal converts to it |
| `buckets` | how many buckets |

## Return value

The bucket, `0` to `buckets - 1`.

## Complexity

Logarithmic in `buckets`; (2) linear in the key's length as well.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // the same keys over 10 buckets and over 11: about one in eleven moves, and only to bucket 10
    int moved = 0, to_new = 0;
    for (uint64_t k = 0; k < 10000; ++k) {
        uint32_t a = hash::jump(k, 10), b = hash::jump(k, 11);
        moved += a != b;
        to_new += a != b && b == 10;
    }
    println("{}", moved == to_new);
    println("{}", moved > 800 && moved < 1000);
    println("{}", hash::jump("user:42", 16) < 16);
}
```

Output:

```text
true
true
true
```

## See also

- [ring](ring/README.md), [rendezvous](rendezvous/README.md): nodes by name
- [sgcl::hash](README.md)
