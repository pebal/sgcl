[sgcl](../../README.md) › [sim](../README.md)

# sgcl::sim::machine

```cpp
#include <sgcl/sim/world.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    class machine;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::sim::machine` is a machine of a run: a [host](host.md) of the run's network, a [disk](disk.md) of its own, an
environment and [accounts](../machine_options.md), made by [world::add_machine](../world/add_machine.md). A task runs
on it through [run](run.md), and so does every task it starts: its connects and listens are the host's, its paths the
disk's, its `io::getenv` and `io::hostname` the machine's, and it runs as the machine's first account (`io::uid`,
`io::current_user`, `io::home_dir`), which owns the files it makes. A machine [crashes](crash.md) and [restarts](restart.md) as a whole. A handle of one word.

## Rules

- A handle: one word, a tracked word to the machine's state, which copies share; [==](operator_cmp.md) says whether
  two are the same machine. A move copies the word: the handle moved from is the same machine.
- A machine made by its [constructor](machine.md) holds none (`!m`): [operator bool](operator_bool.md) and `==` work
  on it, and every other operation throws `std::logic_error` at the call, [run](run.md) before its task is made
  (`sgcl::sim::machine: an operation on an empty handle (default-constructed)`).
- A machine takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<sim::machine>` and `atomic_ref<sim::machine>`, compared by identity.
- A crash stops every task of the machine where it is, for good: no destructor and no code of it runs again; a task
  it awaited, a channel it waited on, a timer it armed wake nothing of it. What the test holds stays.
- After a [restart](restart.md) nothing runs on the machine: the test starts its program anew with [run](run.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](machine.md) | a handle that holds no machine |
| [run](run.md) | a task run on the machine |

#### Devices

| Function | Description |
|---|---|
| [name](name.md) | the machine's name |
| [host](host.md) | its host of the network |
| [disk](disk.md) | its disk |

#### Failures

| Function | Description |
|---|---|
| [crash](crash.md) | every task of the machine stopped; the network and the disk as the kind says |
| [restart](restart.md) | up again, nothing running |
| [is_up](is_up.md) | whether the machine is up |
| [signal](signal.md) | a signal to the machine's `async::signals` channels |
| [set_faults](set_faults.md) | the fault classes that may fire on the machine |
| [operator bool](operator_bool.md) | whether the handle holds a machine |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles are the same machine |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> durable(sim::world w) {
    auto db = w.add_machine("db");
    co_await db.run([]() -> async::task<> {
        auto f = co_await io::async_create("/log");
        co_await f->async_write(string("synced"));
        co_await f->async_sync();
        auto root = co_await io::async_open("/");
        co_await root->async_sync();
    }());
    db.crash(io::crash_kind::power);
    db.restart();
    auto text = co_await db.run(io::async_read_text("/log"));
    println("{}", *text);
}

int main() {
    sim::run(1, durable, {.faults = fault::none});
}
```

Output:

```text
synced
```

## See also

- [world](../world/README.md), [machine_options](../machine_options.md)
- [sgcl::sim](../README.md)
