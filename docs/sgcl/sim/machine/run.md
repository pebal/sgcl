[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::run

```cpp
template<class T>
async::task<T> run(async::task<T> t) const;
```

Returns a task that runs `t` on this machine: its host, its disk, its environment are `t`'s, and the ones
of every task `t` starts. Started as any task is: `co_await` it, `async::go` it.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task, not yet started |

## Return value

A task with `t`'s value.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed), at the call, before a task is made. What `t`
throws, the returned task throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        auto a = w.add_machine("a");
        co_await a.run(io::async_write_file("/where", "on a"));
        bool there = co_await a.run([]() -> async::task<bool> {
            co_return io::exists("/where");
        }());
        bool here = io::exists("/where");
        println("on a: {}, on main: {}", there, here);
    }, {.faults = fault::none});
}
```

Output:

```text
on a: true, on main: false
```

## See also

- [sgcl::sim::machine](README.md)
