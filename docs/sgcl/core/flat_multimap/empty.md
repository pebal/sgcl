[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the map holds no element.

## Parameters

None.

## Return value

`true` when the map is empty, else `false`.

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
    println("{}", s.empty());
    s.clear();
    println("{}", s.empty());
}
```

Output:

```text
false
true
```

## See also

- [size](size.md): the number of elements
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
