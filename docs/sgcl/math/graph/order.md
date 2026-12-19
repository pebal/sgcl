[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::order

```cpp
expected<vector<string>, cycle_error> order() const;
```

A topological order of the nodes: each after all its predecessors, Python's `static_order()`, by Kahn's algorithm.
Of the nodes free at once (all their predecessors placed), the one named first goes first, so the same graph gives
the same order on every machine. A graph with a cycle has no such order: the error names the nodes of one cycle.

## Parameters

None.

## Return value

The nodes in order, or the [cycle_error](../cycle_error/README.md) of a cycle.

## Complexity

Linear in the nodes and the edges, a logarithm of the nodes free at once each.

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
    auto order = g.order();
    for (auto& n : *order) {
        print("{} ", n);
    }
    println("");
    g.add("config", {"app"});
    println("{}", g.order().error().message());
}
```

Output:

```text
config db cache app 
math: the graph has a cycle: config -> db -> app -> config
```

## See also

- [components](components.md): the cycles themselves
- [topological_sorter](../topological_sorter/README.md): the same order handed out as the work is done
- [sgcl::math::graph](README.md)
