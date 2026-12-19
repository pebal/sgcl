[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::crash

```cpp
void crash(io::crash_kind k = io::crash_kind::power) const;
```

Crashes the machine: every task of it stops where it is, for good, and its host and disk crash as the
[kind](../../io/crash_kind.md) says. A process crash closes the host's sockets (a peer reads the end, or a reset) and
keeps every completed write of the disk; a power loss makes the host silent and keeps of the disk what was made
durable and a seeded part of the rest. The machine is down until [restart](restart.md).

## How it works

The machine's ready tasks are taken off the run and held to its end, so that their frames are freed at no time the
collector chooses; a task of the machine that is woken later (a timer, a channel) is dropped. No destructor runs: the
program does not see its own crash. Then the host and the disk crash as their own [crash](../../net/simulated_network-host/crash.md)
and [crash](../../io/simulated_disk/crash.md) do. The cost is linear in the run's ready tasks and the machine's
sockets, and a power loss's in the disk's pending log.

## Parameters

| Parameter | Description |
|---|---|
| `k` | the kind of crash |

## Return value

None.

## Complexity

Linear in the ready tasks, the machine's sockets and its disk's pending log.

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

async::task<> tick_forever(tracked_ptr<int> ticks) {
    for (;;) {
        co_await async::sleep(10ms);
        ++*ticks;
    }
}

int main() {
    tracked_ptr ticks = make_tracked<int>(0);
    sim::run(1, [ticks](sim::world w) -> async::task<> {
        auto m = w.add_machine("worker");
        async::go(m.run(tick_forever(ticks)));
        co_await async::sleep(35ms);
        m.crash(io::crash_kind::process);
        co_await async::sleep(1s);
        println("{} ticks, up: {}", *ticks, m.is_up());
    }, {.faults = fault::none});
}
```

Output:

```text
3 ticks, up: false
```

## See also

- [sgcl::sim::machine](README.md)
