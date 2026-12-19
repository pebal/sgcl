[sgcl](../../README.md) › [math](../README.md) › [topological_sorter](README.md)

# sgcl::math::topological_sorter::of

```cpp
static expected<topological_sorter, cycle_error> of(const graph& g);
```

A sorter of the graph as it is now, Python's `prepare()`: the nodes with no predecessors ready, the rest waiting.
The graph is copied: what is added to it later is not the sorter's. A graph with a cycle has no sorter.

## Parameters

| Parameter | Description |
|---|---|
| `g` | the graph |

## Return value

The sorter, or the [cycle_error](../cycle_error/README.md) of a cycle.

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
    g.add("app", {"db", "cache"});
    g.add("db", {"config"});
    g.add("cache", {"config"});
    auto s = math::topological_sorter::of(g);
    println("{} {}", s->remaining(), s->active());
    g.add("config", {"app"});
    println("{}", math::topological_sorter::of(g).has_value());
}
```

Output:

```text
4 true
false
```

## See also

- [ready](ready.md), [done](done.md)
- [sgcl::math::topological_sorter](README.md)
