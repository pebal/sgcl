[sgcl](../../../README.md) › [async](../../README.md) › [mixin](../README.md) › [task_queue](README.md)

# sgcl::async::mixin::task_queue\<D\>::spawn

```cpp
template<class F>
[[nodiscard]] auto spawn(F f);
```

Starts the task of a coroutine function with captures on this queue, passed without the call:
`q.spawn([x]() -> async::task<int> { ... })`. The closure is moved into a frame of a task of its own, which the
class's [spawn](../../executor/spawn.md) of a task starts on the queue, so its captures live as long as the task. The
task runs on the queue — on the thread that runs an [executor](../../executor/README.md), in the turns of a
[strand](../../strand/README.md) — and stays there whatever wakes it later. Takes part only when `F` is called with no
arguments and returns a task.

A called lambda with captures would not do: a coroutine's frame keeps the closure by `this`, and the closure of a
call dies at the end of the statement ([spawn](../../spawn.md) says why). The class's own `spawn(t)` takes the task
of a named coroutine or of a lambda without captures; both forms are one overload set on the class. The free form,
`async::spawn(f, q)`, is the same ([spawn](../../spawn.md)).

## Parameters

| Parameter | Description |
|---|---|
| `f` | the coroutine function whose task to start |

## Return value

A task of the type `f()` returns, started: `co_await` it or `wait()` for its result (on an executor, run the
executor until it is done). `[[nodiscard]]`: a task object dropped is a task nobody waits for, which runs to its end
all the same; [go](go.md) says that on purpose.

## Complexity

Constant: one allocation, the frame of the task that holds the closure; then a push on the queue, which allocates
nothing, and on a strand the hand-off to the workers when the strand was idle.

## Exceptions

What the move of `F` throws, and what the class's `spawn` throws: none on an executor; on a strand,
`std::system_error` when the hand-off to the workers has to start the scheduler and a worker thread cannot be
started.

## Notes

The task is a task of the library's that holds the closure and awaits the function's task; the function's task
starts when that task first runs, so on an executor it runs one turn later than a task passed to `spawn(t)`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::executor ex;
    int base = 5;
    auto a = ex.spawn([base]() -> async::task<int> {  // the closure kept with the task
        co_return base + 1;
    });
    println("{}", ex.run(std::move(a)));

    async::strand serial;
    int total = 0;  // touched by one task of the strand at a time
    vector<async::task<>> tasks;
    for (int n : {1, 2, 3, 4}) {
        tasks.push_back(serial.spawn([&total, n]() -> async::task<> {
            total += n;
            co_return;
        }));
    }
    for (auto& t : tasks) {
        t.wait();
    }
    println("{}", total);
}
```

Output:

```text
6
10
```

## See also

- [go](go.md): a task started and let go of
- [executor::spawn](../../executor/spawn.md), [strand::spawn](../../strand/spawn.md): the class's own, of a task
- [spawn](../../spawn.md): the same on the pool of workers, and `spawn(f, q)`
- [sgcl::async::mixin::task_queue\<D\>](README.md)
