[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::blocking_pool

```cpp
#include <sgcl/async/blocking.h>   // or <sgcl/async.h>

namespace sgcl::async {
    struct blocking_pool;
}
```

`sgcl::async::blocking_pool` is the program's view of the pool of threads that run the jobs of
[spawn_blocking](../spawn_blocking.md) and [go_blocking](../go_blocking.md): threads apart from the
[scheduler](../scheduler/README.md)'s workers, meant to sit in the kernel in a blocking call while the workers go on with the
tasks. There is one pool per process, and every member is static: the counts, the cap on the threads, how long an idle
thread stays, a wait for every job queued, a stop. It is tokio's blocking pool; Go has none, since its runtime
replaces the thread of a goroutine that blocks in a call.

## Rules

- A job is a managed object holding the closure and the promise of its result: the closure may hold `tracked_ptr`s,
  traced through the job while it runs, and ends with the run, on the pool's thread, before the result is published
  ([spawn_blocking](../spawn_blocking.md)).
- The pool's threads are threads of the program to the collector, like any other; a destructor of a collected object
  may run on one of them as on any. Before a thread parks it clears the dead part of its stack, and while it waits
  the collector reads its stack only down to the stack pointer it published as it parked, so the words a job left
  there keep nothing alive.
- [stop](stop.md), [scheduler::stop](../scheduler/stop.md) and the end of the program run the jobs queued so far to
  their end and join the threads: a job that blocks forever holds the stop forever. The end of the program alone makes
  an exception, for a job in a read or a write of a file that waits in its calls (a terminal's; a FIFO's on macOS:
  [io::file::read](../../io/file/read.md#how-it-works)): once every thread left is in such a call, it lets them go, a
  job still queued then never runs, and a thread whose call returns after that touches nothing more and stays until the
  process ends. The next `spawn_blocking` starts the pool again.
- [wait_idle](wait_idle.md) and [stop](stop.md) block the calling thread: not from a
  task on a worker (debug builds assert).
- A value of `SGCL_BLOCKING_THREADS` that does not read is ignored with one line on stderr, and the default taken.

## How it works

The pool is started by the first job, and grows by one thread at a time, up to its cap, in two cases: a job that finds
no thread idle and none looking for work, and the last looking thread taking a job while more are queued with no thread
idle (below). Neither counts a thread woken for a job and still on its way out of the kernel, which is neither idle nor
looking: a burst of short jobs, submitted faster than a thread wakes, can grow the pool to its cap. A job that finds
every thread busy and the pool at its cap waits in the queue for the next thread to free up, and so does one whose
thread the system refuses to start while another thread is there (with none, `spawn_blocking` and `go_blocking` throw
`std::system_error` and the job never runs: it leaves the queue at once, and what its function captured is the
collector's from then on, however many submits a refusal that lasts meets). A job in a read or a write of a file that waits in its calls (a terminal's; a FIFO's on macOS)
holds its thread until the other end answers: as many of them as the cap make every other job, a regular file's
asynchronous I/O among them, wait in the queue until one returns. The cap is the program's
([set_threads](set_threads.md)), else `SGCL_BLOCKING_THREADS` from the environment (read once, at the first job), else
`config::blocking_threads` (`-DSGCL_BLOCKING_THREADS`); 0 in any of them is the larger of 64 and four times the hardware
concurrency, since the threads block rather than compute.

A thread that has run the jobs it found looks for more before it parks. One thread at a time spins for the
runtime's spin window, the one the workers spin ([scheduler::set_worker_spin](../scheduler/set_worker_spin.md),
`SGCL_WORKER_SPIN_US`, `config::worker_spin_microseconds`, 20 µs; 0 turns it off); the others look once and park.
The spinning thread looks at the queue again after at most four pauses of the processor, so it sees a job within
tens of nanoseconds of its push. While a thread looks, a job submitted is a push on the queue and nothing more: the
looking thread takes it, with no lock of the pool and no wake through the kernel. The last looking thread that takes
a job while more are queued wakes an idle thread for them, or starts one, so that no job waits behind a thread that
is busy. A job that finds no thread looking takes the pool's lock and wakes an idle thread through the kernel, or
starts one; the wake of a parked thread takes 11 to 46 µs (an Apple M2 Ultra under a load of 18). A thread that finds
nothing parks for the idle time (`config::blocking_idle_milliseconds`, 10 s; [set_idle_time](set_idle_time.md)),
counted from the park, and exits when nothing came, so that a program that stopped blocking has no threads for it.
The end of a job wakes who waits for it from the thread that ran it
([spawn_blocking](../spawn_blocking.md#how-it-works)): a task that awaits it is handed, while a worker of the
scheduler looks for work, to the worker that ran it last when that one looks, else to another that looks, with no
wake through the kernel, and goes on the scheduler's global queue with a sleeping worker woken when none looks, as
every task woken from outside the workers is ([scheduler](../scheduler/README.md#how-it-works)).

The queue between the tasks and the pool is a list through the jobs themselves, in a managed object the pool owns: a
push holds the job while it waits and allocates nothing beyond the job, under a lock held for the link alone. A
thread that finds the lock taken spins a bounded while, about 2 ms of its core at most, and then parks until the
release wakes it: past the cap, with more threads at the queue than cores, a holder taken off its core costs each
waiter that spin and no more.
The pool's mutex covers the idle threads, the wake credits and the threads themselves, taken by a submit only when
no thread is looking. The looking costs processor time: the thread that spins does so for up to the window each time
it finds the queue empty, so a program that gives the pool a job now and then pays up to the window of one core per
job, and `set_worker_spin(0s)` gives that back at the price of a wake through the kernel for every job.

## Member types

| Type | Definition |
|---|---|
| [statistics](../blocking_pool-statistics.md) | the threads, the idle ones, the jobs waiting, what `get_statistics` returns |

## Member functions

#### Observers

| Function | Description |
|---|---|
| [get_statistics](get_statistics.md) | the threads, the idle ones, the jobs waiting (static) |
| [max_threads](max_threads.md) | the most threads the pool grows to (static) |
| [idle_time](idle_time.md) | how long an idle thread waits for a job before it exits (static) |

#### Modifiers

| Function | Description |
|---|---|
| [set_threads](set_threads.md) | sets the most threads the pool grows to (static) |
| [set_idle_time](set_idle_time.md) | sets how long an idle thread waits for a job (static) |

#### Operations

| Function | Description |
|---|---|
| [wait_idle](wait_idle.md) | waits until every job queued so far has run (static) |
| [stop](stop.md) | runs the jobs queued to their end and joins the threads (static) |

## Complexity

A job: a push on the queue under its lock; with a thread looking, nothing more, else the pool's lock taken once
and a wake of an idle thread through the kernel, or the start of a thread. A thread runs the jobs it finds one after
another.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int slow_call(int x) {  // holds its thread for 50 ms
    this_thread::sleep_for(50ms);
    return x;
}

async::task<int> calls() {
    vector<async::blocking_task<int>> jobs;
    for (int i : range(4)) {
        jobs.push_back(async::spawn_blocking([i] { return slow_call(i); }));
    }
    int sum = 0;
    for (auto& job : jobs) {
        sum += co_await job;  // the worker is free meanwhile
    }
    co_return sum;
}

async::task<> other() {
    println("another task runs while the calls block");
    co_return;
}

int main() {
    async::scheduler::set_workers(1);  // one worker for both tasks
    auto a = async::spawn(calls());
    auto b = async::spawn(other());
    println("sum {}", a.wait());
    b.wait();
    println("threads of the pool: {}", async::blocking_pool::get_statistics().threads);
}
```

Output:

```text
another task runs while the calls block
sum 6
threads of the pool: 4
```

## See also

- [spawn_blocking](../spawn_blocking.md), [blocking_task](../blocking_task/README.md): a job and its handle
- [go_blocking](../go_blocking.md): a job with no handle
- [scheduler](../scheduler/README.md): the workers the pool keeps free
- [config](../../core/config.md): `SGCL_BLOCKING_THREADS`, `SGCL_BLOCKING_IDLE_MS`
