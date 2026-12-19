[sgcl](../README.md) › [async](README.md)

# sgcl::async::on

```cpp
#include <sgcl/async/executor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class [[nodiscard]] on {
    public:
        template<class Q>
        explicit on(Q& q) noexcept;
        template<class Q>
        on(const Q&&) = delete;

        bool await_ready() const noexcept;

        template<class P>
        bool await_suspend(std::coroutine_handle<P> h);

        void await_resume() const noexcept;
    };
}
```

An awaitable that moves the task to an [executor](executor/README.md) or a [strand](strand/README.md): after
`co_await async::on(ex)` the task goes on on `ex` from the next line, and whatever it awaits from then on wakes it
there. A task already there goes on at once, without a hop. It works from anywhere: from the pool, from another
executor or strand, from a thread that is no worker and no executor (a task resumed by hand). Kotlin's
`withContext(Dispatchers.Main)` with the rest of the block after it; [on_workers](on_workers.md) is the way back
to the pool.

The frame's header is set to the executor and the frame is pushed on its queue; from the push on, the executor's
thread may run it, so the task is never on two threads at once.

The queue is the library's member of [family::task_queue](family/task_queue.md), an executor or a strand, taken by
reference, `const` too: `on` reads the word of the queue and changes nothing of the object. Both constructors take
part only for those two: the frame goes onto the queue's own state, which no contract names, so a queue of the
program's, a member of the family that the free [spawn](spawn.md) and [go](go.md) take, does not compile here, and
neither does a class outside the family, a [task_group](task_group/README.md) among them. A temporary does not
compile, a `const` one too (the deleted constructor takes it), since it would be a queue nobody runs, the task
suspended there for good.

## Parameters

| Parameter | Description |
|---|---|
| `q` | the executor or the strand the task goes on on |

## Return value

An awaitable. `co_await async::on(q)` gives nothing; the task is on `q` when it returns. There is no form for a
thread.

## Complexity

Constant: a push on the executor's queue (an exchange of the tail and a store of a link), with no allocation, and a
wake of its thread or, for a strand, the hand-off to the workers when the strand was idle.

## Exceptions

- The construction: none.
- The `co_await` to an executor: none. To a strand: `std::system_error` when the hand-off to the workers has to
  start the scheduler and a worker thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

thread::id main_thread;

async::task<int> handler(async::executor& ui) {
    co_await async::on_workers();
    int pixels = 640 * 480;  // the heavy part on the pool
    println("decoded on a worker: {}", async::scheduler::on_worker());
    co_await async::on(ui);
    println("shown on the main thread: {}", this_thread::get_id() == main_thread);
    co_return pixels;
}

int main() {
    main_thread = this_thread::get_id();
    async::executor ui;
    println("{} pixels", ui.run(handler(ui)));
}
```

Output:

```text
decoded on a worker: true
shown on the main thread: true
307200 pixels
```

## See also

- [on_workers](on_workers.md): back to the pool
- [executor](executor/README.md), [strand](strand/README.md): where a task goes
- [family::task_queue](family/task_queue.md): the queues, and which of them `on` takes
- [yield](yield.md): to the back of the queue it is on
