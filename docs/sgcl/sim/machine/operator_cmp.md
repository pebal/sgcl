[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::operator==, operator!= (sgcl::sim::machine)

```cpp
friend bool operator==(const machine& a, const machine& b) noexcept;
```

Compares two handles: equal when they are the same machine (a copy of a handle, or the handle moved from), and two
default-constructed handles are equal; `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the machines |

## Return value

`true` for the same machine.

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
using namespace std::chrono_literals;

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        auto a = w.add_machine("a");
        auto copy = a;
        println("{} {}", copy == a, a == w.add_machine("b"));
        co_return;
    });
}
```

Output:

```text
true false
```

## See also

- [sgcl::sim::machine](README.md)
