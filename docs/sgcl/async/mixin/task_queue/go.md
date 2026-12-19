[sgcl](../../../README.md) › [async](../../README.md) › [mixin](../README.md) › [task_queue](README.md)

# sgcl::async::mixin::task_queue\<D\>::go

```cpp
template<class T>
void go(task<T> t);    // (1)
template<class F>
void go(F f);          // (2)
```

Starts a task on this queue and lets go of it: the class's [spawn](../../executor/spawn.md) and a detach. Nobody
waits for the task; it runs to its end on the queue — on the thread that runs an
[executor](../../executor/README.md), in the turns of a [strand](../../strand/README.md) — and what it returns is
dropped. An exception it lets out goes to the handler of [on_unhandled](../../on_unhandled.md).

1. Starts `t`. A task is started once: debug builds assert on a task started already.
2. The same for a coroutine function with captures, passed without the call; the closure is moved into a frame of
   the task's own, so its captures live as long as the task. Takes part only when `F` is called with no arguments
   and returns a task.

The free form, `async::go(f(), q)`, is the same ([go](../../go.md)).

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task to start; not started before |
| `f` | the coroutine function whose task to start |

## Return value

None.

## Complexity

Constant: a push on the queue, with no allocation, and on a strand the hand-off to the workers when the strand was
idle; (2) the frame of the task that holds the closure.

## Exceptions

- (1) What the class's `spawn` throws: none on an executor; on a strand, `std::system_error` when the hand-off to
  the workers has to start the scheduler and a worker thread cannot be started.
- (2) The same, and what the move of `F` throws.

## Notes

The task of (2) is a task of the library's that holds the closure and awaits the function's task; the function's
task starts when that task first runs, so on an executor it runs one turn later than a task passed to (1).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> greet(string who) {
    println("hello, {}", who);
    co_return;
}

int main() {
    async::executor ex;
    ex.go(greet("Ada"));
    string name = "Grace";
    ex.go([name]() -> async::task<> {
        println("hello, {}", name);
        co_return;
    });
    println("{} run", ex.poll());
    println("{} run", ex.poll());
}
```

Output:

```text
hello, Ada
2 run
hello, Grace
1 run
```

On a strand, in its turns, behind the tasks queued before:

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Log {
    vector<string> lines;  // appended to by the strand's tasks only
};

async::task<> write(tracked_ptr<Log> log, string line) {
    log->lines.push_back(line);
    co_return;
}

int main() {
    async::strand serial;
    tracked_ptr log = make_tracked<Log>();
    serial.go(write(log, "opened"));
    serial.go(write(log, "edited"));
    auto last = serial.spawn(write(log, "saved"));  // behind the other two
    last.wait();
    println("{}", log->lines);
}
```

Output:

```text
["opened", "edited", "saved"]
```

## See also

- [spawn](spawn.md): the task of a coroutine function started and kept
- [executor::spawn](../../executor/spawn.md), [strand::spawn](../../strand/spawn.md): a task started and kept
- [go](../../go.md): the same on the pool of workers, and `go(t, q)`
- [sgcl::async::mixin::task_queue\<D\>](README.md)
