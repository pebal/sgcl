[sgcl](../../README.md) › [async](../README.md) › [task_group](README.md)

# sgcl::async::task_group::try_go

```cpp
template<class T>
bool try_go(task<T> t);    // (1)
template<class F>
bool try_go(F f);          // (2)
```

Starts a child as [go](go.md) does, but only when a slot of the group's limit is free now: errgroup's `TryGo`. A group
without a limit always starts it. When the limit is full nothing starts and nothing waits: the call gives `false`.

1. The task `t`; one not started is dropped, never started, when the limit is full (a task spawned already runs on to
   its end, as a dropped started task does).
2. A coroutine function given uncalled: called only when the child starts, so a full limit costs no frame.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the child |
| `f` | the coroutine function whose task is the child |

## Return value

`true` when the child was started, `false` when the limit was full.

## Complexity

Constant: a compare-exchange on the slots, and what [go](go.md) costs when the child starts.

## Exceptions

`std::system_error` when the start of the child must start the scheduler's workers and a thread cannot be started
([README: The rules](../README.md#the-rules), 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::event open;
    async::task_group g(2);
    int started = 0, refused = 0;
    for (int i : range(5)) {
        bool ok = g.try_go([open]() -> async::task<> { co_await open; });
        ok ? ++started : ++refused;
    }
    open.set();
    g.wait();
    println("{} started, {} refused", started, refused);
}
```

Output:

```text
2 started, 3 refused
```

## See also

- [go](go.md): a child that waits for a slot
- [limit](limit.md): the children at once
- [sgcl::async::task_group](README.md)
