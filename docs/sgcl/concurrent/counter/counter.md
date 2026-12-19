[sgcl](../../README.md) › [concurrent](../README.md) › [counter](README.md)

# sgcl::concurrent::counter::counter

```cpp
counter() noexcept;                  // (1)
counter(const counter&) = delete;    // (2)
```

1. A counter at zero, with no cells yet.
2. A counter is not copyable, and not movable: it is an object of one place, as an atomic is.

## Parameters

None.

## Complexity

Constant: nothing allocated until two adds collide.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::counter c;
    println("{} {}", c.value(), c.cells());
}
```

Output:

```text
0 0
```

## See also

- [add](add.md): the count raised
- [sgcl::concurrent::counter](README.md)
