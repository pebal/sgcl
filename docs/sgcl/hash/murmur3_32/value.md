[sgcl](../../README.md) › [hash](../README.md) › [murmur3_32](README.md)

# sgcl::hash::murmur3_32::value

```cpp
uint32_t value() const noexcept;
```

The hash of the bytes hashed so far. It ends nothing: the hasher mixes the tail and the length into a copy,
and [update](update.md) may go on after it.

## Parameters

None.

## Return value

The hash, a `uint32_t`.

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
    hash::murmur3_32 h;
    h.update("hello");
    println("{:08x}", h.value());
    h.update(", world");
    println("{}", h.value() == hash::murmur3_32::of("hello, world"));
}
```

Output:

```text
248bfa47
true
```

## See also

- [digest](digest.md): the same as bytes
- [of](../mixin/hasher/of.md): the hash of data in one call
- [sgcl::hash::murmur3_32](README.md)
