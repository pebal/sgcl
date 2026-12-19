[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::explore_summary

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    struct explore_summary {
        size_t seeds = 0;
        uint64_t steps = 0;
        duration wall = duration::zero();
        size_t faults = 0;
        vector<string> never_reached;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [explore](explore.md) covered when no seed failed.

## Member objects

| Member | Description |
|---|---|
| `seeds` | the seeds run |
| `steps` | their steps, summed |
| `wall` | the real time explore took |
| `faults` | the faults that fired, summed |
| `never_reached` | the names given to [world::sometimes](world/sometimes.md) never true in any seed: a fault class that never fired, a crash that never hit a write; a scenario can require it empty to show it covers what it claims |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::explore([](sim::world w) -> async::task<> {
        w.sometimes(w.seed() > 1000, "a large seed");
        co_return;
    }, {.seeds = 10});
    println("{} seeds; never: {}", r->seeds, r->never_reached[0]);
}
```

Output:

```text
10 seeds; never: a large seed
```

## See also

- [explore](explore.md)
- [sgcl::sim](README.md)
