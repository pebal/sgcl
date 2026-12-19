[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::operator==, operator!= (sgcl::sim::world)

```cpp
friend bool operator==(const world& a, const world& b) noexcept;
```

Compares two handles: equal when they are the same run (a copy of a handle, or the handle moved from), and two
default-constructed handles are equal; `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the worlds |

## Return value

`true` for the same run.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        sim::world copy = w;
        println("{} {}", copy == w, w == sim::world());
        co_return;
    });
}
```

Output:

```text
true false
```

## See also

- [sgcl::sim::world](README.md)
