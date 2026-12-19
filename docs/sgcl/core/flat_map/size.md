[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::size

```cpp
size_type size() const noexcept;
```

Returns the number of elements: the size of the vector of the keys.

## Parameters

None.

## Return value

The number of elements in the map.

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
    flat_map<int, int> s = {{1, 10}, {2, 20}};
    println("{}", s.size());
}
```

Output:

```text
2
```

## See also

- [empty](empty.md): checks whether the map is empty
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
