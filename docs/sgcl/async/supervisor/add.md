[sgcl](../../README.md) › [async](../README.md) › [supervisor](README.md)

# sgcl::async::supervisor::add

```cpp
template<class F>
void add(string name, F start, child_restart restart = child_restart::permanent) const;
```

Adds a child: `start` is called by [run](run.md) each time the child is started, with the child's
[stop_token](../stop_token/README.md) when it takes one, and gives the child's task. `restart` says when it is started
again ([child_restart](../child_restart.md)): `permanent` whenever it ends, `transient` only after a failure,
`temporary` never. Children are started in the order they were added, which is the order `rest_for_one` reads.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the child's name, in the reports of its ends and in a supervisor_error |
| `start` | a coroutine function of a `stop_token`, or of nothing, giving `task<>` or `task<expected<void, E>>` |
| `restart` | when the child is started again |

## Return value

None.

## Complexity

Constant: the child's entry and `start` moved into a managed function.

## Exceptions

`logic_error` when a run of the supervisor goes on.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> watcher(async::stop_token stop) {
    co_await stop.stopped();
}

int main() {
    async::supervisor s;
    s.add("watcher", [](async::stop_token t) { return watcher(t); });
    s.add("cleanup", []() -> async::task<> { co_return; }, async::child_restart::temporary);
    println("{}", s.children());
}
```

Output:

```text
2
```

## See also

- [run](run.md): the children started and kept up
- [child_restart](../child_restart.md): when a child is started again
- [sgcl::async::supervisor](README.md)
