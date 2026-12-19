[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::machine

```cpp
machine() noexcept;
```

Makes a handle that holds no machine; a machine of a run comes from [world::add_machine](../world/add_machine.md) or
[world::main_machine](../world/main_machine.md). On a machine that holds none, [operator bool](operator_bool.md) is
`false` and `==` compares; every other operation throws `std::logic_error` at the call, [run](run.md) before its task
is made.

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
    sim::machine m;
    println("{}", bool(m));
    try {
        m.name();
    } catch (const logic_error& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
false
sgcl::sim::machine: an operation on an empty handle (default-constructed)
```

## See also

- [sgcl::sim::machine](README.md)
