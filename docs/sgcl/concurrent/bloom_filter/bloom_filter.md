[sgcl](../../README.md) › [concurrent](../README.md) › [bloom_filter](README.md)

# sgcl::concurrent::bloom_filter::bloom_filter

```cpp
explicit bloom_filter(size_t expected_items, double false_positive_rate = 0.01);    // (1)
bloom_filter(const bloom_filter&) noexcept = default;                               // (2)
bloom_filter(bloom_filter&&) noexcept = default;                                    // (3)
```

1. A filter of the optimal shape for `expected_items` keys and a rate of false positives: *m* = −*n* ln *p* / ln²2
   bits, rounded up to whole words of 64, and *k* = *m*/*n* ln 2 hashes, from 1 to 64. An expected count of zero is
   one. More keys than expected may be added; the rate grows with them ([false_positive_rate](false_positive_rate.md)).
   *m* is computed and checked against the bound of 2^40 bits before anything is allocated
   ([README: Rules](README.md#rules)).
2. A handle of the same filter: the copy shares the bits.
3. The same, taken from the other handle, which stands for the same filter still.

## Parameters

| Parameter | Description |
|---|---|
| `expected_items` | the keys the filter is made for, *n* |
| `false_positive_rate` | the rate of false positives at *n* keys, *p*, in (0, 1); 1% by default |

## Complexity

- (1) Linear in *m*: the bits allocated, zero.
- (2–3) Constant.

## Exceptions

- (1) `invalid_argument` for a rate outside (0, 1), or NaN, and for a shape of more than 2^40 bits, too many keys for
  the rate ("sgcl::concurrent::bloom_filter: a shape of more than 2^40 bits (too many items for the rate)").
- (2–3) None.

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
    concurrent::bloom_filter f(1'000'000, 0.001);
    println("{} bits, {} hashes", f.bit_count(), f.hash_count());
    concurrent::bloom_filter same = f;
    println("{}", same == f);
}
```

Output:

```text
14377600 bits, 10 hashes
true
```

## See also

- [with_size](with_size.md): a shape given outright
- [sgcl::concurrent::bloom_filter](README.md)
