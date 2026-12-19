[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::main_machine

```cpp
machine main_machine() const;
```

Returns the test's own machine: "main" at 10.0.0.1, with a disk of its own. The test's task runs on
it, and so does every task it starts without a [machine::run](../machine/run.md).

## Parameters

None.

## Return value

The main machine.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        println("{} {}", w.main_machine().name(), w.main_machine().host().address().to_string());
        co_return;
    });
}
```

Output:

```text
main 10.0.0.1
```

## See also

- [sgcl::sim::world](README.md)
