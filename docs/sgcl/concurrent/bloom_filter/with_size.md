[sgcl](../../README.md) › [concurrent](../README.md) › [bloom_filter](README.md)

# sgcl::concurrent::bloom_filter::with_size

```cpp
static bloom_filter with_size(size_t bits, unsigned hashes);
```

A filter of `bits` bits, rounded up to whole words of 64 (at least one), and `hashes` positions a key: for a shape
computed elsewhere, or the shape of another filter to merge with ([merge](merge.md) takes filters of one shape).

## Parameters

| Parameter | Description |
|---|---|
| `bits` | the bits, *m*, at most 2^40 |
| `hashes` | the positions a key, *k*, from 1 to 64 |

## Return value

The filter, every bit unset.

## Complexity

Linear in the bits: allocated, zero.

## Exceptions

- `invalid_argument` for `hashes` outside 1 to 64 ("sgcl::concurrent::bloom_filter: hashes from 1 to 64").
- `invalid_argument` for more than 2^40 bits ("sgcl::concurrent::bloom_filter: more than 2^40 bits"), checked before
  `bits` is rounded up: 2^40 itself is a multiple of 64, and passes.

## Notes

A shape up to 2^40 bits is allocated, not refused: one past the managed heap's ceiling ends the process when its
allocation is refused, as every refused managed allocation ends it. On a machine of 64 GiB the ceiling is about 90 %
of it: 61 847 529 030 bytes as a process printed it, about 2^38.85 bits. The bound refuses only the shapes no machine
of up to about 140 GiB could hold ([README: Rules](README.md#rules)).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto f = concurrent::bloom_filter::with_size(1000, 4);
    println("{} {}", f.bit_count(), f.hash_count());

    try {
        concurrent::bloom_filter::with_size(uint64_t(1) << 41, 4);  // 2^41 bits, 256 GiB
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
1024 4
sgcl::concurrent::bloom_filter: more than 2^40 bits
```

## See also

- [(constructor)](bloom_filter.md): the optimal shape for a count and a rate
- [sgcl::concurrent::bloom_filter](README.md)
