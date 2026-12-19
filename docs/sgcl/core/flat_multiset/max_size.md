[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::max_size

```cpp
size_type max_size() const noexcept;
```

Returns the largest number of elements the set may hold: what its vector may hold.

## Parameters

None.

## Return value

The largest number of elements.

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
    println("{}", s.max_size() > s.size());
}
```

Output:

```text
true
```

## See also

- [size](size.md): the number of elements
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
