[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::scenario

```cpp
const string& scenario() const;
```

Returns the name of the [scenario](../scenario/README.md) that failed; empty for a function given to [run](../run.md) or [explore](../explore.md).

## Parameters

None.

## Return value

The name.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the failure is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> always(sim::world w) {
    w.check(false, "never holds");
    co_return;
}

sim::scenario named("always fails", always);

int main() {
    auto r = sim::explore(named, {.seeds = 1, .run = {.trace = sim::trace_level::off}});
    println("{}", r.error().scenario());
}
```

Output:

```text
always fails
```

## See also

- [sgcl::sim::failure](README.md)
