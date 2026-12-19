[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::init

```cpp
namespace sgcl::sim {
    void init(int argc, char** argv);
}
```

What `main` calls first in a program that [explores](explore.md) a [scenario](scenario/README.md) in processes. In a
worker process (one whose environment has `SGCL_SIM_WORKER`, which explore sets) it reads the scenario's seeds from
standard input, runs them, writes a line of each one's result on standard output, and ends the process when the input
ends: the rest of `main` never runs there. In any other process it records the command line, which explore starts
its workers with, and returns.

## Parameters

| Parameter | Description |
|---|---|
| `argc`, `argv` | main's |

## Return value

None.

## Complexity

Constant in the program; a worker's seeds in a worker.

## Exceptions

None. A worker whose scenario the program does not register ends with status 2 and a line on stderr.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> sleeps(sim::world w) {
    co_await async::sleep(duration(std::chrono::milliseconds(w.random().next_int(1, 100))));
}

sim::scenario sleeping("sleeps", sleeps);

int main(int argc, char** argv) {
    sim::init(argc, argv);   // a worker process runs its seeds here and ends
    auto r = sim::explore(sleeping, {.seeds = 40, .workers = 2});
    println("{} seeds passed", r->seeds);
}
```

Output:

```text
40 seeds passed
```

## See also

- [explore](explore.md)
- [scenario](scenario/README.md)
- [sgcl::sim](README.md)
