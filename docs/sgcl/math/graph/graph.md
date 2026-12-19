[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::graph

```cpp
graph();
```

Makes a graph of no nodes.

## Parameters

None.

## Complexity

Constant: one managed object.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    println("{} {}", g.size(), g.empty());
}
```

Output:

```text
0 true
```

## See also

- [add](add.md)
- [sgcl::math::graph](README.md)
