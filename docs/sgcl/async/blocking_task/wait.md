[sgcl](../../README.md) › [async](../README.md) › [blocking_task](README.md)

# sgcl::async::blocking_task\<T\>::wait, operator co_await

```cpp
T wait();                                // (1)
awaiter operator co_await() noexcept;    // (2)
```

Waits for the job and gives its result: what the job's function returned, moved out of the job, or what it threw,
rethrown.

1. On a thread: blocks the calling thread until the job ran. Not from a task on a worker, which it would take from
   every other task: a build with assertions says so at the call, the job done already or not (`wait() blocks the
   worker: co_await the job from a task`).
2. In a task: `co_await job` suspends the task until the job ran, with no thread held, and resumes it on a worker,
   in its [strand](../strand/README.md)'s turn or on its [executor](../executor/README.md).

## How it works

- (1) A job that ended already is read at once. Otherwise the thread spins on the job's end for the runtime's spin
  window ([scheduler::set_worker_spin](../scheduler/set_worker_spin.md), `SGCL_WORKER_SPIN_US`,
  `config::worker_spin_microseconds`, 20 µs by default; 0 turns it off), looking again after at most four pauses of
  the processor, then blocks in the kernel until the job's thread wakes it. A job that ends within the window is so
  waited for with no wake of this thread through the kernel; a wait that lasts longer costs the thread the window of
  processor time before it blocks, and its wake through the kernel 1 to 17 µs (an Apple M2 Ultra under a load of 18).
- (2) A job that ended already is read at once. Otherwise the task suspends with no spin and adds itself to the job's
  list of waiters, and the job's end makes it ready from the pool's thread: while a worker looks for work, it is
  handed to the worker that ran it last when that one looks, else to another worker that looks, with no wake through
  the kernel; with none looking it goes on the global queue and a sleeping worker is woken
  ([scheduler](../scheduler/README.md#how-it-works)). A task of a strand resumes in the strand's turn, one of an
  executor on the executor's thread. The round trip of a job that does nothing is 0.94 to 1.18 µs (an Apple M2 Ultra
  under a load of 7), two hand-offs between threads ([spawn_blocking](../spawn_blocking.md#how-it-works)).

## Parameters

None.

## Return value

- (1) What the function returned (nothing for a `blocking_task<void>`).
- (2) The awaitable; `co_await` gives the same.

## Complexity

Constant, besides the wait for the job.

## Exceptions

- (1) What the job's function threw, rethrown.
- (2) The call: none. Carried out, by `co_await`: what the job's function threw, rethrown.

## Notes

The result is moved out of the job: the handle is waited for once. [result](result.md) reads it in place.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> in_a_task() {
    co_return co_await async::spawn_blocking([] { return 2; });
}

int main() {
    println("{}", async::spawn_blocking([] { return 1; }).wait());
    println("{}", async::spawn(in_a_task()).wait());
    async::spawn_blocking([] { println("a job of nothing"); }).wait();
}
```

Output:

```text
1
2
a job of nothing
```

## See also

- [result](result.md): the result read in place
- [on_done](on_done.md): the wait as a case of a select
- [sgcl::async::blocking_task\<T\>](README.md)
