[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::max

```cpp
const value_type& max() const noexcept;
```

Returns the element with the largest key: the last element, in constant time, in place of the walk of
[mixin::container_ops](../mixin/container_ops/README.md). The set is not empty.

## Parameters

None.

## Return value

The last element.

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
    flat_multiset<string> s = {"b", "a", "c"};
    println("{}", s.max());
}
```

Output:

```text
c
```

## See also

- [min](min.md): the element with the smallest key
- [begin, cbegin](begin.md): an iterator to the beginning
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
