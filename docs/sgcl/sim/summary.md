[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::summary

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    struct summary {
        uint64_t steps = 0;
        duration elapsed = duration::zero();
        uint64_t trace_hash = 0;
        size_t faults = 0;
        vector<string> reached;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

A run that passed ([run](run.md)): what it did. Two runs of the same seed and options have the same summary.

## Member objects

| Member | Description |
|---|---|
| `steps` | the steps the run took: tasks resumed and jobs run |
| `elapsed` | the virtual time the run took |
| `trace_hash` | the hash of the run's [trace](trace.md): equal for the same run |
| `faults` | the faults that fired |
| `reached` | the names given to [world::sometimes](world/sometimes.md) that were true |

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
        co_await async::sleep(250ms);
        w.sometimes(true, "slept");
    }, {.faults = fault::none});
    println("{} {} {}", r->elapsed.to_string(), r->faults, r->reached[0]);
}
```

Output:

```text
250ms 0 slept
```

## See also

- [run](run.md)
- [sgcl::sim](README.md)
