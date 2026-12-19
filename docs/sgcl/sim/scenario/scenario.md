[sgcl](../../README.md) › [sim](../README.md) › [scenario](README.md)

# sgcl::sim::scenario::scenario

```cpp
scenario(const char* name, test_type test) noexcept;    // (1)
scenario(const scenario&) = delete;                     // (2)
```

1. Registers `test` under `name` in the program's registry; at namespace scope, before main. The name is kept as
   the pointer given, not copied: a literal, or a text that lives as long as the scenario (one made at namespace
   scope lives to the end of the program).
2. Not copied: a scenario is a place in the registry.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name, unique in the program, kept as the pointer: a literal, or a text that lives as long as the scenario |
| `test` | the test: `async::task<> (*)(world)` |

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

async::task<> nothing(sim::world) {
    co_return;
}

sim::scenario registered("does nothing", nothing);

int main() {
    println("{}", registered.name());
}
```

Output:

```text
does nothing
```

## See also

- [sgcl::sim::scenario](README.md)
