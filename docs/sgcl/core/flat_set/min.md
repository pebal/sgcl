[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::min

```cpp
const value_type& min() const noexcept;
```

Returns the element with the smallest key: the first element, in constant time, in place of the walk of
[mixin::container_ops](../mixin/container_ops/README.md). The set is not empty.

## Parameters

None.

## Return value

The first element.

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
    flat_set<string> s = {"b", "a", "c"};
    println("{}", s.min());
}
```

Output:

```text
a
```

## See also

- [max](max.md): the element with the largest key
- [begin, cbegin](begin.md): an iterator to the beginning
- [sgcl::flat_set\<Key, Compare\>](README.md)
