[sgcl](../../README.md) › [hash](../README.md) › [murmur3_128](README.md)

# sgcl::hash::murmur3_128::value

```cpp
pair<uint64_t, uint64_t> value() const noexcept;
```

The hash of the bytes hashed so far: its two halves, h1 and h2, as the reference leaves them (Cassandra's
token is h1 as a signed number, `int64_t(h1)`). It ends nothing: the hasher mixes the tail and the length into a copy,
and [update](update.md) may go on after it.

## Parameters

None.

## Return value

The hash, a `pair` of `uint64_t`: h1, then h2.

## Complexity

Constant: the bytes still buffered, fewer than a block, and the final mix.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::murmur3_128 h;
    h.update("hello");
    auto [h1, h2] = h.value();
    println("{:016x} {:016x}", h1, h2);
    h.update(", world");
    println("{}", h.value() == hash::murmur3_128::of("hello, world"));
}
```

Output:

```text
cbd8a7b341bd9b02 5b1e906a48ae1d19
true
```

## See also

- [digest](digest.md): the same as bytes
- [of](../mixin/hasher/of.md): the hash of data in one call
- [sgcl::hash::murmur3_128](README.md)
