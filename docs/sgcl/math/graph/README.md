[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::graph

```cpp
#include <sgcl/math/graph.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class graph;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::graph` is a directed graph of named nodes in the sense of dependencies: [add](add.md)`(node,
predecessors)` puts an edge from each predecessor to the node, the node coming after them, as Python's `graphlib`
has it. What a program orders this way: the migrations of a database, the steps of a build, the modules it starts,
the tasks of a DAG. [order](order.md) is a topological order (Kahn's algorithm, ties broken by the order the nodes
were first named, so the result is fixed), or the [cycle_error](../cycle_error/README.md) of a cycle;
[components](components.md) are the strongly connected components (Tarjan's), the cycles of the graph and the order
among them; a [topological_sorter](../topological_sorter/README.md) hands the nodes out as their predecessors are done.
Go's standard library has no graph; Python has `graphlib` and Java none.

## Rules

- **A handle.** One word to the nodes and edges: a copy shares them and is equal to it
  ([operator==](operator_cmp.md)), [clone](clone.md) copies them into another graph. A moved-from graph is the same
  graph, a move of the word being a copy; the default constructor makes the state, so there is no empty graph. A
  graph takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<math::graph>`
  and `atomic_ref<math::graph>`, compared by identity.
- **Not synchronized.** One thread or task at a time adds; any number may read when none adds.
- **Edges are a set**: a node or an edge named again is not added twice. A node among its own predecessors is an
  edge to itself, a cycle.

## How it works

The state holds the names in the order they were first met, an index of them (a hash map of the name to its
number), and for each node the lists of its successors and of its predecessors, numbers of 4 bytes, all managed
memory: a graph let go of is counted by the collector's trigger, so 300 graphs of 2000 nodes, let go of one after
another, peak at 15.0 to 15.4 MB, where they peaked at 18.1 to 18.5 MB while the lists were plain memory.

An edge named again is found by a scan of its predecessor's successors while there are at most 16 of them. Past 16,
a node's edges are also kept in an index of the graph's: open addressing over a managed array of 8-byte slots, an
edge's slot chosen by the library's keyed hash (the names are the program's input), the array at most half full and
doubled when it would pass that, so 16 to 32 bytes an edge of such a node. An [add](add.md) thus costs a constant
time a predecessor whatever the node's successors: a hub of 80 000 successors is built in about 0.02 s, where a scan
took 2 s. A graph of one hub and its successors measured 337 bytes a node, the name, the lists and the index
together. The successors keep the order they were added in for every result.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](graph.md) | a graph of no nodes |
| [clone](clone.md) | a graph of the same nodes and edges that changes on its own |

#### Modifiers

| Function | Description |
|---|---|
| [add](add.md) | a node after its predecessors |

#### Lookup

| Function | Description |
|---|---|
| [contains](contains.md) | checks whether a node is in the graph |
| [predecessors](predecessors.md) | the nodes a node comes after |
| [successors](successors.md) | the nodes that come after a node |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the number of nodes |
| [empty](empty.md) | checks whether there are no nodes |
| [nodes](nodes.md) | the nodes in the order they were first named |

#### Operations

| Function | Description |
|---|---|
| [order](order.md) | a topological order, or the cycle that prevents one |
| [components](components.md) | the strongly connected components, in a topological order |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same graph |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph migrations;
    migrations.add("003_orders", {"001_users", "002_products"});
    migrations.add("002_products", {"001_users"});
    migrations.add("004_index", {"003_orders"});
    auto order = migrations.order();
    for (auto& m : *order) {
        println("{}", m);
    }
}
```

Output:

```text
001_users
002_products
003_orders
004_index
```

## See also

- [topological_sorter](../topological_sorter/README.md): the order handed out as the work is done
- [cycle_error](../cycle_error/README.md)
- [sgcl::math](../README.md)
