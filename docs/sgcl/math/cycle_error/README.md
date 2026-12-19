[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::cycle_error

```cpp
#include <sgcl/math/graph.h>   // or <sgcl/math.h>

namespace sgcl::math {
    struct cycle_error {
        using families = sgcl::families<sgcl::family::error>;

        vector<string> cycle;

        string message() const;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::cycle_error` is why a [graph](../graph/README.md) has no order and no
[topological_sorter](../topological_sorter/README.md): the nodes of one of its cycles, each with an edge to the next and
the last with an edge back to the first, Python's `CycleError`. The graph's [components](../graph/components.md) give
every cycle at once.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- An aggregate: built with its nodes alone, `math::cycle_error{{"a", "b"}}`, with a designated initializer,
  `math::cycle_error{.cycle = {"a", "b"}}`, or with empty braces.

## Member objects

| Member | Description |
|---|---|
| `cycle` | the nodes of the cycle, in the order of its edges |

## Member functions

| Function | Description |
|---|---|
| [message](message.md) | the cycle as text |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    g.add("init", {"config"});
    g.add("config", {"log"});
    g.add("log", {"init"});
    auto order = g.order();
    println("{}", order.error().cycle.size());
    println("{}", order.error().message());
}
```

Output:

```text
3
math: the graph has a cycle: log -> config -> init -> log
```

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::cycle_error nodes{{"a", "b"}};
    math::cycle_error named{.cycle = {"x"}};
    math::cycle_error none{};
    println("{}", nodes.message());
    println("{}", named.message());
    println("{}", none.cycle.size());
}
```

Output:

```text
math: the graph has a cycle: a -> b -> a
math: the graph has a cycle: x -> x
0
```

## See also

- [order](../graph/order.md), [of](../topological_sorter/of.md)
- [sgcl::math](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
