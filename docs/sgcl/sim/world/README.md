[sgcl](../../README.md) › [sim](../README.md)

# sgcl::sim::world

```cpp
#include <sgcl/sim/world.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    class world;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::sim::world` is the run a test is in, given to the test's function: its [machines](add_machine.md), its
[network](network.md), its clock, its own stream of chance ([random](random.md)), and the [checks](check.md) that fail
it. A handle of one word; copies are the same run, and a task the test starts may take it by value.

## Rules

- A handle: one word, a tracked word to the run's state, which copies share; [==](operator_cmp.md) says whether two
  are the same run. A move copies the word: the handle moved from is the same run.
- A world made by its [constructor](world.md) holds no run (`!w`): [operator bool](operator_bool.md) and `==` work on
  it, and every other operation throws `std::logic_error` at the call
  (`sgcl::sim::world: an operation on an empty handle (default-constructed)`).
- A world takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<sim::world>` and `atomic_ref<sim::world>`, compared by identity.
- A world exists for its run: its handle used after the run's end touches a run that is over.
- The test's own code runs on the [main machine](main_machine.md); what it starts on another machine goes through
  [machine::run](../machine/run.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](world.md) | a handle that holds no run |

#### Machines and devices

| Function | Description |
|---|---|
| [add_machine](add_machine.md) | a machine of the run: a host, a disk, an environment |
| [main_machine](main_machine.md) | the test's own machine |
| [network](network.md) | the run's network: links, partitions, heals |

#### The run

| Function | Description |
|---|---|
| [seed](seed.md) | the run's seed |
| [now](now.md) | the run's clock |
| [random](random.md) | a generator of the test's own stream |
| [set_faults](set_faults.md) | the fault classes that may fire from now on |
| [check](check.md) | fails the run when false |
| [sometimes](sometimes.md) | a property explore expects reached in some seed |
| [operator bool](operator_bool.md) | whether the handle holds a run |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles are the same run |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> pinged(sim::world w) {
    time_point t0 = w.now();
    auto server = w.add_machine("server");
    auto l = co_await server.run(net::tcp::async_listen(":7"));
    async::go(server.run([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        co_await c->async_write("pong\n");
    }(*l)));
    auto c = co_await net::tcp::async_connect("server:7");
    auto line = co_await c->async_read_line();
    w.check(line && *line && **line == "pong", "the server answered");
    println("{} after {}", **line, duration(w.now() - t0).to_string());
}

int main() {
    sim::run(1, pinged, {.faults = fault::none, .link = {.latency = 5ms}});
}
```

Output:

```text
pong after 10ms
```

## See also

- [machine](../machine/README.md)
- [sgcl::sim](../README.md)
