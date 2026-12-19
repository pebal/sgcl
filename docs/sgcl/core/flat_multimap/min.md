[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::min

```cpp
const_reference min() const noexcept;
```

Returns the element with the smallest key: the first element, in constant time, in place of the walk of
[mixin::container_ops](../mixin/container_ops/README.md). The map is not empty.

## Parameters

None.

## Return value

The first element as a pair of references to its key and its value.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<string, int> m = {{"b", 2}, {"a", 1}, {"c", 3}};
    auto [key, value] = m.min();
    println("{} {}", key, value);
}
```

Output:

```text
a 1
```

## See also

- [max](max.md): the element with the largest key
- [begin, cbegin](begin.md): an iterator to the beginning
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
