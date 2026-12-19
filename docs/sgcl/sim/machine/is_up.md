[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::is_up

```cpp
bool is_up() const;
```

Checks whether the machine is up: made, or restarted since its last crash.

## Parameters

None.

## Return value

`true` when up.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
        auto m = w.add_machine("m");
        println("{}", m.is_up());
        m.crash();
        println("{}", m.is_up());
        co_return;
    });
}
```

Output:

```text
true
false
```

## See also

- [sgcl::sim::machine](README.md)
