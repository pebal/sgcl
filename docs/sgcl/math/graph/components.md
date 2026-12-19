[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::components

```cpp
vector<vector<string>> components() const;
```

The strongly connected components: the largest sets of nodes each reachable from each other, every node in
exactly one, by Tarjan's algorithm (without recursion, for graphs of any depth). A component comes before every
component it has an edge to, so the list is a topological order of the graph the components make; the nodes of a
component are in the order they were first named. A graph without cycles has a component of one node each; a
component of more than one node, or of one node with an edge to itself, is a cycle.

## Parameters

None.

## Return value

The components, a new vector of vectors.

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
    g.add("b", {"a"});
    g.add("c", {"b"});
    g.add("a", {"c"});  // a -> b -> c -> a
    g.add("d", {"c"});
    for (auto& component : g.components()) {
        for (auto& n : component) {
            print("{} ", n);
        }
        println("");
    }
}
```

Output:

```text
b a c 
d 
```

## See also

- [order](order.md)
- [sgcl::math::graph](README.md)
