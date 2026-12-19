[sgcl](../../README.md) › [hash](../README.md) › [murmur3_128](README.md)

# sgcl::hash::murmur3_128::reset

```cpp
void reset() noexcept;
```

Puts the hasher back as it was made: no bytes, and the seed it was made with.

## Parameters

None.

## Return value

None.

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
    hash::murmur3_128 h(7);
    h.update("first");
    h.reset();
    h.update("second");
    println("{}", h.value() == hash::murmur3_128::of("second", 7));
}
```

Output:

```text
true
```

## See also

- [(constructor)](murmur3_128.md): a new hasher
- [sgcl::hash::murmur3_128](README.md)
