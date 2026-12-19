[sgcl](../../README.md) › [concurrent](../README.md) › [count_min_sketch](README.md)

# sgcl::concurrent::count_min_sketch::add

```cpp
void add(string_view key, uint64_t count = 1) noexcept;         // (1)
void add(span<const byte> key, uint64_t count = 1) noexcept;    // (2)
void add(uint64_t key, uint64_t count = 1) noexcept;            // (3)
```

Adds `count` to the key: to one counter of each row, atomically, so threads add at once without a lock, and to the
[total](total.md).

1. Text: a literal, a `std::string`, a [string](../../core/string/README.md).
2. Bytes: a `span<const byte>`, and what converts to one: a slice of bytes, a `vector<byte>`, a `std::vector` or
   a `std::array` of bytes, an array of bytes; a member of [family::bytes](../../core/family/bytes.md) passes its
   `as_span()`; text goes to (1). The span is read during the call and not kept.
3. A number, hashed as its eight bytes, little-endian.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |
| `count` | how much to add; one by default |

## Return value

None.

## Complexity

Constant: one hash, *d* counters.

## Exceptions

None.

## Notes

The hash is XXH3 with the seed 0, the same in every process: keys an adversary chooses can be computed to share a
chosen key's counters in every row and raise its estimate as far as they like, and the sketch does not catch it
([README: Rules](README.md#rules), the limit, when it holds and what lifting it takes).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::count_min_sketch bytes_sent;
    bytes_sent.add("client-7", 1500);
    bytes_sent.add("client-7", 500);
    println("{}", bytes_sent.estimate("client-7"));
}
```

Output:

```text
2000
```

## See also

- [estimate](estimate.md)
- [sgcl::concurrent::count_min_sketch](README.md)
