[sgcl](../../README.md) › [sim](../README.md)

# sgcl::sim::scenario

```cpp
#include <sgcl/sim/run.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    class scenario;
}
```

`sgcl::sim::scenario` is a test registered by name, for [explore](../explore.md)'s worker processes: made at
namespace scope, it links itself into the program's registry, so that a worker started with
`SGCL_SIM_WORKER=<name>` finds its function after [init](../init.md). A constant: a name and a function pointer, no
tracked word; not copied.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](scenario.md) | registers the test under its name |

#### Observers

| Function | Description |
|---|---|
| [name](name.md) | the scenario's name |
| [test](test.md) | its function |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> quick(sim::world) {
    co_await async::sleep(1ms);
}

sim::scenario quick_one("quick", quick);

int main(int argc, char** argv) {
    sim::init(argc, argv);
    auto r = sim::explore(quick_one, {.seeds = 12, .workers = 3});
    println("{}: {} seeds", quick_one.name(), r->seeds);
}
```

Output:

```text
quick: 12 seeds
```

## See also

- [explore](../explore.md), [init](../init.md)
- [sgcl::sim](../README.md)
