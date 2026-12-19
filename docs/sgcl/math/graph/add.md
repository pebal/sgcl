[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::add

```cpp
void add(const string& node, span<const string> predecessors = {});          // (1)
void add(const string& node, std::initializer_list<string> predecessors);    // (2)
```

Adds the node after each of its predecessors: an edge from each of them to it, Python's `TopologicalSorter.add`.
Every name met is a node, a predecessor named for the first time included; a node or an edge named again is not
added twice, so a node's predecessors may come in several calls. The node among its own predecessors is an edge to
itself, a cycle: [order](order.md) answers with a [cycle_error](../cycle_error/README.md) of that node alone.

1. The predecessors from any contiguous memory of strings: a [vector](../../core/vector/README.md), an array, a
   [slice](../../core/slice/README.md). The list is read and the names are kept, never the list.
2. The same, for a list in braces: `g.add("app", {"db", "cache"})`.

## How it works

An edge named again is found by a scan of the predecessor's successors while it has at most 16, and past that
through an index of the graph's edges (open addressing under the library's keyed hash, at most half full), so an
add costs a constant time a predecessor however many successors it has: a node named as the predecessor of n nodes
costs O(n) in all, not O(n²).

## Parameters

| Parameter | Description |
|---|---|
| `node` | the node |
| `predecessors` | the nodes it comes after, the ones it depends on |

## Return value

None.

## Complexity

Linear in the predecessors (amortized: the index doubles as it fills).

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
    g.add("app", {"db"});  // again: nothing new
    for (auto& n : g.predecessors("app")) {
        print("{} ", n);
    }
    println("");
    println("{}", g.size());

    vector<string> steps = {"lint", "build"};
    g.add("test", steps);
    g.add("loop", {"loop"});
    println("{} {}", g.predecessors("test").size(), g.order().error().message());
}
```

Output:

```text
db cache 
4
2 math: the graph has a cycle: loop -> loop
```

## See also

- [order](order.md)
- [sgcl::math::graph](README.md)
