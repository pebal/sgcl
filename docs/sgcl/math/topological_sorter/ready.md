[sgcl](../../README.md) › [math](../README.md) › [topological_sorter](README.md)

# sgcl::math::topological_sorter::ready

```cpp
vector<string> ready();
```

The nodes ready now that were not handed out before: every predecessor of each is [done](done.md). Each node once,
in the order it became ready, Python's `get_ready()`. Empty when nothing is ready until a node handed out is done.

## Parameters

None.

## Return value

The nodes, a new vector; empty for none.

## Complexity

Linear in the nodes handed out.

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
    for (auto& n : s->ready()) {
        print("{} ", n);
    }
    println("");
    println("{}", s->ready().size());
    s->done("config");
    for (auto& n : s->ready()) {
        print("{} ", n);
    }
    println("");
}
```

Output:

```text
config 
0
db cache 
```

## See also

- [done](done.md), [active](active.md)
- [sgcl::math::topological_sorter](README.md)
