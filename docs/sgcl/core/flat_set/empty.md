[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::empty

```cpp
bool empty() const noexcept;
```

Checks whether the set holds no element.

## Parameters

None.

## Return value

`true` when the set is empty, else `false`.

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
    flat_set<int> s = {1, 2};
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
- [sgcl::flat_set\<Key, Compare\>](README.md)
