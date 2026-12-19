[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::faults

```cpp
const vector<string>& faults() const;
```

Returns the ids of the faults that fired in the failed run, in the order they fired; after
[explore](../explore.md)'s shrinking, only the ones the failure needs. Given to [options](../options.md)`::allow`,
they replay the failure without the noise of the others.

## Parameters

None.

## Return value

The fault ids.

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

int main() {
    sim::options o;
    o.faults = fault::user;   // the program's points alone
    o.swarm = false;
    o.site_activation = 1.0;
    o.site_rate = 1.0;
    o.trace = sim::trace_level::off;
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        w.check(!buggify(), "the program's point fired");
        co_return;
    }, o);
    println("{}", r.error().faults().size());
}
```

Output:

```text
1
```

## See also

- [sgcl::sim::failure](README.md)
