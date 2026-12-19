[sgcl](../../README.md) › [async](../README.md) › [strand](README.md)

# sgcl::async::strand::spawn

```cpp
template<class T>
[[nodiscard]] task<T> spawn(task<T> t);
```

Starts a task on this strand: it is queued behind the strand's other tasks and run by a worker in its turn, never at
the same time as another task of the strand. The task stays on the strand: whatever wakes it later, it comes back
through the strand's queue. It inherits the [task-locals](../task_local/README.md) of the task that spawns it. A task
is started once: debug builds assert on a task started already.

The `spawn` of a coroutine function with captures, passed without the call,
`s.spawn([x]() -> async::task<int> { ... })`, is [mixin::task_queue](../mixin/task_queue/README.md)'s
([spawn](../mixin/task_queue/spawn.md)), built over this one; the two are one overload set on the strand. The free
form, `async::spawn(f(), s)`, is the same ([spawn](../spawn.md)).

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task to start; not started before |

## Return value

The task, started: `co_await` it or `wait()` for its result. `[[nodiscard]]`: a task object dropped is a task
nobody waits for, which runs to its end all the same; [go](../mixin/task_queue/go.md) says that on purpose.

## Complexity

Constant: a push on the strand's queue, with no allocation, and the hand-off to the workers when the strand was idle.

## Exceptions

`std::system_error` when the hand-off to the workers has to start the scheduler and a worker thread cannot be
started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> add(int& total, int n) {  // on the strand: a plain int, no lock
    for (int i : range(n)) {
        ++total;
        if (i % 100 == 99) {
            co_await async::yield();
        }
    }
}

int main() {
    async::strand serial;
    int total = 0;
    vector<async::task<>> tasks;
    for (int i : range(4)) {
        tasks.push_back(serial.spawn(add(total, 1000)));
    }
    for (auto& t : tasks) {
        t.wait();
    }
    println("{}", total);
}
```

Output:

```text
4000
```

## See also

- [go](../mixin/task_queue/go.md): a task started and let go of
- [spawn](../mixin/task_queue/spawn.md): the task of a coroutine function with captures
- [executor::spawn](../executor/spawn.md): a task started on an executor
- [spawn](../spawn.md): a task started on the pool of workers
- [sgcl::async::strand](README.md)
