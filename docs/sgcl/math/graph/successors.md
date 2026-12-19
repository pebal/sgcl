[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::successors

```cpp
vector<string> successors(string_view node) const;
```

The nodes that come after the node, the ones its edges go to, in the order the edges were added; none for a node not in the graph.

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node |

## Return value

The nodes, a new vector.

## Complexity

Linear in the node's successors.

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
    for (auto& n : g.successors("config")) {
        print("{} ", n);
    }
    println("");
}
```

Output:

```text
db cache 
```

## See also

- [predecessors](predecessors.md)
- [sgcl::math::graph](README.md)
