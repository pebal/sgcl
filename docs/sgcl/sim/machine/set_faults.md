[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::set_faults

```cpp
void set_faults(fault f) const;
```

Sets the fault classes that may fire in the machine's tasks, within the run's: only the database's disk fails, say.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the classes; `fault::none` for none |

## Return value

None.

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
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto calm = w.add_machine("calm");
        calm.set_faults(fault::none);
        bool fired = co_await calm.run([]() -> async::task<bool> { co_return buggify(); }());
        println("on calm: {}, on main: {}", fired, buggify());
    }, {.swarm = false, .site_activation = 1.0, .site_rate = 1.0});
}
```

Output:

```text
on calm: false, on main: true
```

## See also

- [sgcl::sim::machine](README.md)
