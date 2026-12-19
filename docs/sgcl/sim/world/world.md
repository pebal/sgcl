[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::world

```cpp
world() noexcept;
```

Makes a handle that holds no run. A test gets its world from [run](../run.md) or [explore](../explore.md). On a
world that holds none, [operator bool](operator_bool.md) is `false` and `==` compares; every other operation throws
`std::logic_error` at the call.

## Parameters

None.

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
    sim::world w;
    println("{} {}", bool(w), w == sim::world());
    try {
        w.seed();
    } catch (const logic_error& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
false true
sgcl::sim::world: an operation on an empty handle (default-constructed)
```

## See also

- [sgcl::sim::world](README.md)
