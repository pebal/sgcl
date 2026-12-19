[sgcl](../../README.md) › [math](../README.md) › [topological_sorter](README.md)

# sgcl::math::topological_sorter::remaining

```cpp
size_t remaining() const noexcept;
```

The nodes not [done](done.md) yet.

## Parameters

None.

## Return value

Their number.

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
    auto s = math::topological_sorter::of(g);
    s->done(s->ready()[0]);
    println("{}", s->remaining());
}
```

Output:

```text
3
```

## See also

- [active](active.md)
- [sgcl::math::topological_sorter](README.md)
