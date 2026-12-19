[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::size

```cpp
size_type size() const noexcept;
```

Returns the number of elements: the size of the vector of the keys.

## Parameters

None.

## Return value

The number of elements in the set.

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
    flat_multiset<int> s = {1, 2};
    println("{}", s.size());
}
```

Output:

```text
2
```

## See also

- [empty](empty.md): checks whether the set is empty
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
