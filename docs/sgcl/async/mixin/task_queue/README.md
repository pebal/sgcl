[sgcl](../../../README.md) › [async](../../README.md) › [mixin](../README.md)

# sgcl::async::mixin::task_queue\<D\>

```cpp
#include <sgcl/async/mixin/task_queue.h>   // or <sgcl/async.h>

namespace sgcl::async::mixin {
    template<class D>
    class task_queue;
}
```

`sgcl::async::mixin::task_queue<D>` is the provider of [family::task_queue](../../family/task_queue.md), the queues
of tasks run by their own rule: an [executor](../../executor/README.md), run by a thread of the program's choosing,
and a [strand](../../strand/README.md), run on the workers one task at a time. The class's own
[spawn](../../executor/spawn.md) of a task starts the task there and gives its handle, the contract of the family;
what the provider gives are the forms built over that `spawn`, the same for both: [go](go.md) of a task, started and
let go of, and [spawn](spawn.md) and [go](go.md) of a coroutine function with captures, passed uncalled.

Both queues of the module derive it, and a queue of the program may: the forms need only its `spawn(t)`. The class
declares the family in its own `families` line; the provider declares nothing. The free [spawn](../../spawn.md) and
[go](../../go.md) with a queue take any member of the family, with or without the provider; `co_await async::on(q)`
([on](../../on.md)) takes the library's two alone. It has no virtual function and no state of its own. A
[task_group](../../task_group/README.md) is no queue: its `spawn` starts a child of a scope on the workers, and
nothing runs on the group itself; nor is the [scheduler](../../scheduler/README.md), the pool every queue hands its
work to.

## Rules

- **What the class gives.** `D` names itself as the argument (`class strand : public mixin::task_queue<strand>`),
  declares [family::task_queue](../../family/task_queue.md) in its own line, and has `spawn(task<T>)`. The provider
  reaches the class through `self()`, a cast of itself to `D`; `spawn(f)` gives what the class's `spawn` of the
  function's task gives, computed at the call.
- **Beside the class's own.** The class keeps `spawn(t)` and names the provider's `spawn(f)` with
  `using task_queue::spawn;`, so `q.spawn(t)` and `q.spawn(f)` are one overload set; `go` is the provider's alone,
  and a class's own `go` would hide it.
- **The queue by reference.** A queue is neither copied nor moved, and the forms are not `const`: they push on the
  queue.
- **What the member's `spawn` does, the forms do:** a task started on an executor runs on the thread that runs it,
  one on a strand in the strand's turn, and stays there whatever wakes it later.
- **An empty base.** The class keeps its size and its layout. The provider's default constructor is public, its
  copy constructor and assignment protected: it is copied only with its class, never taken by value apart from it.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: an executor stays 32 bytes, a strand one word. The forms are inline in the header and call the class's
own `spawn(t)`, with no virtual call: `go(t)` is that `spawn` and a detach, `spawn(f)` the `spawn` of a task of the
library's that holds the closure in its frame and awaits the function's task, `go(f)` the same let go of. They cost
what the class's `spawn` costs — a push on the queue, with no allocation — and, for a function, the frame of the task
that holds the closure.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The queue that derives the provider and names itself as the argument (`class strand : public mixin::task_queue<strand>`). It declares [family::task_queue](../../family/task_queue.md) in its own line and gives `spawn(task<T>)`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [go](go.md) | starts a task, or the task of a coroutine function, on the queue and lets go of it |
| [spawn](spawn.md) | starts the task of a coroutine function on the queue |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A queue of the program: every task goes through a strand and is counted;
// the provider gives go(t), spawn(f) and go(f) over the class's spawn(t)
class counted_queue
: public async::mixin::task_queue<counted_queue> {
public:
    using families = sgcl::families<async::family::task_queue>;

    template<class T>
    async::task<T> spawn(async::task<T> t) {
        ++_spawned;
        return _serial.spawn(std::move(t));
    }

    using task_queue::spawn;

    int spawned() const {
        return _spawned;
    }

private:
    async::strand _serial;
    int _spawned = 0;
};

int main() {
    async::executor here;
    counted_queue queue;
    int count = 0;  // touched by one task at a time, in the strand's turns
    auto first = queue.spawn([&count]() -> async::task<> {
        ++count;
        co_return;
    });
    auto second = queue.spawn([&count]() -> async::task<> {
        ++count;
        co_return;
    });
    here.run_until(first);
    here.run_until(second);
    println("{} {}", count, queue.spawned());
}
```

Output:

```text
2 2
```

## See also

- [family::task_queue](../../family/task_queue.md): the contract, and the form a function takes
- [executor](../../executor/README.md), [strand](../../strand/README.md): the queues that derive it
- [on](../../on.md): a task moved to a queue
- [the mixins of async](../README.md)
