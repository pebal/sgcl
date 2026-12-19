[sgcl](../../README.md) › [sim](../README.md) › [world](README.md)

# sgcl::sim::world::set_faults

```cpp
void set_faults(fault f) const;
```

Sets the fault classes that may fire from now on, within the run's swarm: a test makes its setup quiet
and lets the faults in once its program runs.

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
        w.set_faults(fault::none);
        w.check(!buggify(), "quiet");
        co_return;
    }, {.swarm = false, .site_activation = 1.0, .site_rate = 1.0});
    println("{}", bool(r));
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::world](README.md)
