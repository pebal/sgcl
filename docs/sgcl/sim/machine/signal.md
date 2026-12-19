[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::signal

```cpp
void signal(int number) const;
```

Sends the signal's number to the [async::signals](../../async/signals.md) channels the machine's tasks
registered for it, without waiting, as the process's signal thread does. No handler is installed and no thread starts
in a run: a channel of another machine gets nothing.

## Parameters

| Parameter | Description |
|---|---|
| `number` | the signal's number (`SIGTERM`), 1 to 63 |

## Return value

None.

## Complexity

Linear in the machine's registrations.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

#include <csignal>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> wait_for_term(tracked_ptr<int> got) {
    auto sig = async::signals({SIGTERM});
    *got = (co_await sig.receive()).value_or(-1);
}

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        auto svc = w.add_machine("svc");
        tracked_ptr got = make_tracked<int>(0);
        async::go(svc.run(wait_for_term(got)));
        co_await async::sleep(1ms);
        svc.signal(SIGTERM);
        co_await async::sleep(1ms);
        println("{}", *got == SIGTERM);
    }, {.faults = fault::none});
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::machine](README.md)
