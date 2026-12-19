[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::clone

```cpp
graph clone() const;
```

A graph of the same nodes and edges that changes on its own: a copy shares the graph, a clone copies it.

## Parameters

None.

## Return value

The new graph.

## Complexity

Linear in the nodes and the edges.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    g.add("a");
    auto shared = g;
    auto own = g.clone();
    g.add("b", {"a"});
    println("{} {}", shared.size(), own.size());
}
```

Output:

```text
2 1
```

## See also

- [sgcl::math::graph](README.md)
