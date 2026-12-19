[sgcl](../../README.md) › [hash](../README.md) › [murmur3_128](README.md)

# sgcl::hash::murmur3_128::murmur3_128

```cpp
murmur3_128() noexcept = default;                // (1)
explicit murmur3_128(uint32_t seed) noexcept;    // (2)
```

Makes a hasher of no bytes yet.

1. With the seed 0: its values are those of `murmur3_128::of(data)`.
2. With `seed`: its values are those of `murmur3_128::of(data, seed)`, in every run and on every machine.

## Parameters

| Parameter | Description |
|---|---|
| `seed` | the seed, a number of 32 bits |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::murmur3_128 plain;
    hash::murmur3_128 seeded(42);
    plain.update("hello");
    seeded.update("hello");
    println("{} {}", plain.value() == hash::murmur3_128::of("hello"), seeded.value() == hash::murmur3_128::of("hello", 42));
    println("{}", plain.value() == seeded.value());
}
```

Output:

```text
true true
false
```

## See also

- [of](../mixin/hasher/of.md): the hash in one call, with a seed or without
- [sgcl::hash::murmur3_128](README.md)
