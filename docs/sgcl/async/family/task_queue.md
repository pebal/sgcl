[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::task_queue

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct task_queue;  // spawn(t) -> task<T>
}
```

The family of the queues of tasks run by their own rule: whatever starts a task there and gives its handle, and
declares the family in one line. Its members are [executor](../executor/README.md), run by a thread of the program's
choosing, and [strand](../strand/README.md), run on the workers one task at a time. The rule, and the thread that
runs what the queue holds, are the member's. The family is static: a function over it takes the full class and calls
its operations through its own type.

## Contract

What a function over `req::declares<async::family::task_queue> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `spawn(t)` | `spawn(task<T>)`, exactly `task<T>` (asked of `task<int>`) | starts the task on the queue and gives its handle: `co_await`, `wait()` or `detach()` | required | a push onto the queue |

`go` of a task, and `spawn` and `go` of a coroutine function, are [mixin::task_queue](../mixin/task_queue/README.md)'s
over the class's `spawn(t)`; an executor's `run`, `run_until` and `poll` are its own, not the family's.

## Implications

`task_queue` implies nothing and is implied by nothing.

## Provider

[mixin::task_queue\<D\>](../mixin/task_queue/README.md) gives [go](../mixin/task_queue/go.md) of a task and
[spawn](../mixin/task_queue/spawn.md) and `go` of a coroutine function with captures, each over the class's own
`spawn(t)`, inline.

## Value

None. Nothing in the library keeps a queue whose type it does not know; a task's frame keeps the library's queue it
runs on.

## The form of a function

- A function over any queue takes the full class, `req::declares<async::family::task_queue> auto& q`, and calls
  `q.spawn(t)`; the class's own member runs, a static call, and nothing is made at the call. The contract is asked
  of the class without its `const`, and a queue's `spawn` is not `const`: a `const` queue passes the constraint and
  fails at the call in the body.
- The module takes a member in two places. The free [spawn](../spawn.md) and [go](../go.md) with a queue,
  `async::spawn(t, q)` and `async::go(f, q)`, take any queue, the program's included, and refuse a `const` one at
  the call: the queue's own `go` and `spawn` of a function run where it has them, its `spawn(t)` otherwise. `co_await async::`[on](../on.md)`(q)` takes
  the library's two alone, an executor or a strand: it moves the frame onto the queue's own state, which no contract
  names, so a program's queue is refused at the call.
- A test checks membership with `static_assert(req::declares<T, async::family::task_queue>)`, and its negation for a
  type outside the family: a [task_group](../task_group/README.md), a class of the program with `spawn(t)` and no
  line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::task_queue>;`, and a `spawn(t)` for every
task type; it may derive `mixin::task_queue<D>` for the forms over it. The free `spawn` and `go` take it then, as
every function of the form above does; `on` does not.

## Satisfied by

- [executor](../executor/README.md), [strand](../strand/README.md), and a class derived from either;
- a class with the line and `spawn(t)`, with or without the provider.

Not by a [task_group](../task_group/README.md), whose `spawn` starts a child of a scope on the workers and runs
nothing on the group, the [scheduler](../scheduler/README.md), a [supervisor](../supervisor/README.md), nor by a class
with the same member and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <concepts>
#include <utility>

using namespace sgcl;

async::task<int> square(int x) {
    co_return x * x;
}

// A queue of the program's: each task counted, then run on the workers
class counted {
public:
    using families = sgcl::families<async::family::task_queue>;

    template<class T>
    async::task<T> spawn(async::task<T> t) {
        ++started;
        return async::spawn(std::move(t));
    }

    int started = 0;
};

// Any queue: a task there, and the thread that runs the executor until it is done
int on_queue(req::declares<async::family::task_queue> auto& queue, async::executor& here, int x) {
    auto t = async::spawn(square(x), queue);
    here.run_until(t);
    return t.result();
}

int main() {
    async::executor here;
    async::strand serial;
    counted mine;
    println("{} {} {}", on_queue(here, here, 6), on_queue(serial, here, 7), on_queue(mine, here, 8));
    async::go(square(9), mine);
    println("{} started", mine.started);
    println("{} {}", std::constructible_from<async::on, counted&>,
            std::constructible_from<async::on, async::strand&>);
    println("{}", req::declares<async::task_group, async::family::task_queue>);
}
```

Output:

```text
36 49 64
2 started
false true
false
```

## See also

- [The families of async](README.md)
- [mixin::task_queue](../mixin/task_queue/README.md): the forms over `spawn(t)`
- [spawn](../spawn.md), [go](../go.md): a task started on any queue
- [on](../on.md): a task moved onto the library's queues
- [req::declares](../../core/req/declares.md)
