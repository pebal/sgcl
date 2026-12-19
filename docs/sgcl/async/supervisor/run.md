[sgcl](../../README.md) › [async](../README.md) › [supervisor](README.md)

# sgcl::async::supervisor::run

```cpp
task<expected<void, supervisor_error>> run(stop_token stop = stop_token()) const;
```

Starts the children in order, each under a stop source of its own, a child of `stop`, and keeps them up: a child that
ends is started again by its [child_restart](../child_restart.md) and the supervisor's
[strategy](../restart_strategy.md), after the policy's wait. A task: `co_await s.run(token)` in a task, or a child of
another supervisor (`[s](async::stop_token t) { return s.run(t); }`), and `s.run(token).wait()` on a thread. The run
ends:

- with a value when `stop` is stopped: every child is stopped through its token and its end received first;
- with a value when every child has ended for good (the temporary ones, and the transient ones that succeeded);
- with [supervisor_error](../supervisor_error/README.md) when a restart is one past `max_restarts` within `within`:
  every child is stopped and its end received first.

Each end is told to `on_exit` of the options, or written to stderr for a failure.

## Parameters

| Parameter | Description |
|---|---|
| `stop` | the token whose stop ends the run; an empty token, the default, for a run that ends only by its children |

## Return value

The task of the run, which gives a value, or the supervisor_error of the child that ended too often.

## Complexity

A start of each child, and what its restarts cost: the stop and the ends of a group, the policy's wait, the starts.

## Exceptions

`logic_error` from the task when a run of the supervisor goes on already; what `on_exit` throws comes out of the run.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor s({.max_restarts = 2, .on_exit = [](const async::child_exit&) {}});
    s.add("doomed", []() -> async::task<> { throw runtime_error("no config"); co_return; });
    auto r = s.run().wait();
    println("{}", r.error().message());
}
```

Output:

```text
the child doomed ended more than 2 times within 5s: no config
```

## See also

- [add](add.md): the children
- [supervisor_error](../supervisor_error/README.md): why a run gave up
- [sgcl::async::supervisor](README.md)
