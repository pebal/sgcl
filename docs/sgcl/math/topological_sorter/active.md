[sgcl](../../README.md) › [math](../README.md) › [topological_sorter](README.md)

# sgcl::math::topological_sorter::active

```cpp
bool active() const noexcept;
```

Checks whether there is work left: a node not [done](done.md) yet, ready, handed out or waiting. Python's `is_active()`.

## Parameters

None.

## Return value

`true` while a node is not done.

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
    int rounds = 0;
    while (s->active()) {
        for (auto& n : s->ready()) {
            s->done(n);
        }
        ++rounds;
    }
    println("{}", rounds);
}
```

Output:

```text
3
```

## See also

- [remaining](remaining.md)
- [sgcl::math::topological_sorter](README.md)
