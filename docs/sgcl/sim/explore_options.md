[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::explore_options

```cpp
#include <sgcl/sim/options.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    struct explore_options {
        uint64_t first_seed = 1;
        size_t seeds = 1000;
        unsigned workers = 1;
        duration wall_limit = duration::zero();
        bool shrink = true;
        size_t shrink_runs = 200;
        bool mix_schedules = true;
        options run;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

How [explore](explore.md) runs its seeds. A plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `first_seed` | the first seed; the others follow it; 1 by default |
| `seeds` | how many seeds; 1000 by default |
| `workers` | processes; more than 1 needs a [scenario](scenario/README.md) and [init](init.md) in main; 1 by default |
| `wall_limit` | stop after this much real time, looked at after each seed (0: none) |
| `shrink` | a failure's faults cut down to the ones it needs; on by default |
| `shrink_runs` | the most runs the shrinking may take; 200 by default |
| `mix_schedules` | every fourth seed with `schedule::pct` at a depth of 2 to 4; on by default |
| `run` | every seed's [options](options.md) |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::explore_options e;
    e.first_seed = 100;
    e.seeds = 20;
    auto r = sim::explore([](sim::world) -> async::task<> { co_return; }, e);
    println("{} seeds", r->seeds);
}
```

Output:

```text
20 seeds
```

## See also

- [explore](explore.md)
- [sgcl::sim](README.md)
