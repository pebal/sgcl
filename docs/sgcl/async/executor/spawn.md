[sgcl](../../README.md) › [async](../README.md) › [executor](README.md)

# sgcl::async::executor::spawn

```cpp
template<class T>
[[nodiscard]] task<T> spawn(task<T> t);
```

Starts a task on this executor: it is queued here, and runs when the thread that runs the executor comes to it. The
task stays on the executor: whatever wakes it later, it is resumed on the executor's thread. It inherits the
[task-locals](../task_local/README.md) of the task that spawns it. A task is started once: debug builds assert on a
task started already.

The `spawn` of a coroutine function with captures, passed without the call,
`ex.spawn([x]() -> async::task<int> { ... })`, is [mixin::task_queue](../mixin/task_queue/README.md)'s
([spawn](../mixin/task_queue/spawn.md)), built over this one; the two are one overload set on the executor. The free
form, `async::spawn(f(), ex)`, is the same ([spawn](../spawn.md)).

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task to start; not started before |

## Return value

The task, started: `co_await` it or run the executor until it is done ([run_until](run_until.md)) for its result.
`[[nodiscard]]`: a task object dropped is a task nobody waits for, which runs to its end all the same;
[go](../mixin/task_queue/go.md) says that on purpose.

## Complexity

Constant: a push on the executor's queue, with no allocation.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> twice(int x) {
    co_return 2 * x;
}

int main() {
    async::executor ex;
    auto a = ex.spawn(twice(10));
    auto b = ex.spawn(twice(3));
    ex.run_until(a);
    ex.run_until(b);
    println("{} {}", a.result(), b.result());
}
```

Output:

```text
20 6
```

## See also

- [go](../mixin/task_queue/go.md): a task started and let go of
- [spawn](../mixin/task_queue/spawn.md): the task of a coroutine function with captures
- [spawn](../spawn.md): the same on the pool of workers, and `spawn(t, ex)`
- [strand::spawn](../strand/spawn.md): a task started on a strand
- [sgcl::async::executor](README.md)
