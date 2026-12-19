[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::empty

```cpp
bool empty() const noexcept;
```

Checks whether the graph has no nodes.

## Parameters

None.

## Return value

`true` when it has none.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    println("{}", g.empty());
    g.add("a");
    println("{}", g.empty());
}
```

Output:

```text
true
false
```

## See also

- [size](size.md)
- [sgcl::math::graph](README.md)
