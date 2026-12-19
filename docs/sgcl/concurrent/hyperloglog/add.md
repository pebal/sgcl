[sgcl](../../README.md) › [concurrent](../README.md) › [hyperloglog](README.md)

# sgcl::concurrent::hyperloglog::add

```cpp
void add(string_view key) noexcept;         // (1)
void add(span<const byte> key) noexcept;    // (2)
void add(uint64_t key) noexcept;            // (3)
```

Counts the key: its register raised to the rank of its hash, by an atomic maximum, so threads add at once without a
lock. A key added again changes nothing.

1. Text: a literal, a `std::string`, a [string](../../core/string/README.md).
2. Bytes: a `span<const byte>`, and what converts to one: a slice of bytes, a `vector<byte>`, a `std::vector` or
   a `std::array` of bytes, an array of bytes; a member of [family::bytes](../../core/family/bytes.md) passes its
   `as_span()`; text goes to (1). The span is read during the call and not kept.
3. A number, hashed as its eight bytes, little-endian.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |

## Return value

None.

## Complexity

Constant: one hash, one register.

## Exceptions

None.

## Notes

The hash is XXH3 with the seed 0, the same in every process: keys an adversary chooses can be computed to raise the
estimate by a large factor with one key, or to be counted as none, and the sketch does not catch it
([README: Rules](README.md#rules), the limit, when it holds and what lifting it takes).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::hyperloglog h;
    h.add("ann");
    h.add("ann");
    h.add(42);
    println("{:.0f}", h.estimate());
}
```

Output:

```text
2
```

## See also

- [estimate](estimate.md)
- [sgcl::concurrent::hyperloglog](README.md)
