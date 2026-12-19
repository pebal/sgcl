[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::contains

```cpp
bool contains(string_view node) const noexcept;
```

Checks whether the graph has the node.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node |

## Return value

`true` when the node is in the graph.

## Complexity

Constant on average.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    g.add("app", {"db", "cache"});
    g.add("db", {"config"});
    g.add("cache", {"config"});
    println("{} {}", g.contains("config"), g.contains("log"));
}
```

Output:

```text
true false
```

## See also

- [nodes](nodes.md)
- [sgcl::math::graph](README.md)
