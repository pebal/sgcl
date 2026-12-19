[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::nodes

```cpp
vector<string> nodes() const;
```

The nodes, in the order they were first named.

## Parameters

None.

## Return value

The nodes, a new vector.

## Complexity

Linear in the nodes.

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
    for (auto& n : g.nodes()) {
        print("{} ", n);
    }
    println("");
}
```

Output:

```text
app db cache config 
```

## See also

- [order](order.md)
- [sgcl::math::graph](README.md)
