[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::max_size

```cpp
size_type max_size() const noexcept;
```

Returns the largest number of elements the map may hold: what its vectors may hold.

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
    flat_multimap<int, int> s = {{1, 10}, {2, 20}};
    println("{}", s.max_size() > s.size());
}
```

Output:

```text
true
```

## See also

- [size](size.md): the number of elements
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
