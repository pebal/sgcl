[sgcl](../../README.md) › [math](../README.md) › [topological_sorter](README.md)

# sgcl::math::topological_sorter::done

```cpp
void done(string_view node);
```

Marks the node finished, Python's `done()`: each successor whose predecessors are now all done becomes ready, for
the next [ready](ready.md).

## Parameters

| Parameter | Description |
|---|---|
| `node` | a node [ready](ready.md) handed out |

## Return value

None.

## Complexity

Linear in the node's successors.

## Exceptions

- `invalid_argument` when the node is not in the graph, was not handed out by `ready()`, or is done already; its
  message names the node, its control characters written as `\xHH`.

The sorter is as it was.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    math::graph g;
    g.add("app", {"db", "cache"});
    g.add("db", {"config"});
    g.add("cache", {"config"});
    auto s = math::topological_sorter::of(g);
    for (auto& n : s->ready()) {
        s->done(n);
    }
    for (auto& n : s->ready()) {
        print("{} ", n);
    }
    println("");
    try {
        s->done("app");
    } catch (const std::invalid_argument&) {
        println("app is not ready");
    }
}
```

Output:

```text
db cache 
app is not ready
```

## See also

- [ready](ready.md)
- [sgcl::math::topological_sorter](README.md)
