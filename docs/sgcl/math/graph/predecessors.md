[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::predecessors

```cpp
vector<string> predecessors(string_view node) const;
```

The nodes the node comes after, the ones with an edge to it, in the order their edges were added; none for a node not in the graph.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node |

## Return value

The nodes, a new vector.

## Complexity

Linear in the node's predecessors.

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
    for (auto& n : g.predecessors("app")) {
        print("{} ", n);
    }
    println("");
    println("{}", g.predecessors("log").size());
}
```

Output:

```text
db cache 
0
```

## See also

- [successors](successors.md)
- [sgcl::math::graph](README.md)
