[sgcl](../../README.md) › [math](../README.md) › [graph](README.md)

# sgcl::math::graph::size

```cpp
size_t size() const noexcept;
```

The number of nodes.

## Parameters

None.

## Return value

The number of nodes.

## Complexity

Constant.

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
    println("{}", g.size());
}
```

Output:

```text
4
```

## See also

- [empty](empty.md)
- [sgcl::math::graph](README.md)
