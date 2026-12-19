[sgcl](../README.md) › [async](README.md)

# sgcl::async::spawn_blocking

```cpp
#include <sgcl/async/blocking.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class F>
    auto spawn_blocking(F f);
}
```

Runs a blocking call off the workers. A worker of the [scheduler](scheduler/README.md) runs every task that is ready, and a
call that blocks it (a file read without the reactor, `getaddrinfo`, a C library, a database driver) takes it from all
of them for as long as the call lasts. `co_await async::spawn_blocking(f)` runs `f` on the
[blocking pool](blocking_pool/README.md) instead, threads apart from the workers and meant to sit in the kernel, and hands
back what `f` returned, or rethrows what it threw: the task holds no thread while the call runs, and the workers go
on with the other tasks. A thread waits for it with `spawn_blocking(f).wait()`, never a task on a worker: a build with
assertions says so at the call, the job done already or not ([blocking_task::wait](blocking_task/wait.md)).

This is tokio's `spawn_blocking` and Java's `Executors.newCachedThreadPool` under a `co_await`. Go's answer is a
goroutine whose thread the runtime replaces while it is in the call, which C++ coroutines cannot do, so the call goes
to a thread that is nobody's worker.

`f` is moved into a job, a managed object that holds the closure and the [promise](promise/README.md) the result comes back
through, so the closure may capture `tracked_ptr`s by value: they are traced through the job's pointer map while
`f` runs. The closure ends when the run ends: what it captured is destroyed on the pool's thread after what `f`
returned or threw is stored and before the waiter is woken, so a waiter that sees the result sees the captures gone,
and a handle kept after its result was read holds nothing `f` captured. A result therefore never points into what the
closure captured by value: a `string_view`, a `span` or a pointer into a captured `std::string` or vector dangles at the
wake, where a value or a [slice](../core/slice/README.md) with its owner lasts. `T` is what `f` returns, decayed: a
reference `f` returns is copied into the result. A job that never ran (its submit threw) ends its closure in its sweep.
What it captures by reference must outlive the job, which a task's locals do while the task awaits it; a task that drops the
handle and goes on must not have lent it a reference. The job runs whether or not the handle is kept: a handle
dropped is a job whose result nobody reads, what `f` throws included, and the job is the collector's once it ran. A
call nobody waits for goes through [go_blocking](go_blocking.md), which keeps no handle and gives what `f` throws to
[on_unhandled](on_unhandled.md)'s handler.

## How it works

`f` is moved into the job and the job pushed on the pool's queue. A thread of the pool that is looking for work
takes it with no wake through the kernel; with none looking, an idle thread is woken through the kernel or a thread
started ([blocking_pool](blocking_pool/README.md#how-it-works)). `f` runs on that thread. When it ends, the thread
puts the result in the promise and wakes who waits for it: a thread in `wait()` that still spins sees it at once,
one that blocks in the kernel is woken through it. A task that awaits it is made ready from the pool's thread, as
every task woken from outside the workers is ([scheduler](scheduler/README.md#how-it-works)): while a worker looks
for work, the task is handed to the worker that ran it last when that one looks, else to another worker that looks,
which resumes it with no wake through the kernel and wakes no other worker for it unless it sees more work waiting;
with no worker looking, it goes on the global queue and a sleeping worker is woken through the kernel. A task of a
[strand](strand/README.md) resumes in the strand's turn, one of an [executor](executor/README.md) on the executor's
thread.

Both spins are the runtime's window ([scheduler::set_worker_spin](scheduler/set_worker_spin.md), 20 µs by default;
0 turns it off): one thread of the pool at a time spins for the next job after its own, the others park at once, and
a thread's `wait()` spins on the job's end before it blocks. A spin looks again after at most four pauses of the
processor, so it sees the job or the end within tens of nanoseconds of its write. While both last, a round trip from
a thread hands the job and its result between two cores and wakes nobody through the kernel. Past the window, a job
costs a wake of the pool's parked thread through the kernel, and a second wake for the waiter when its own window
ran out too. The spins cost processor time: up to the window by a thread of the pool after each job that leaves the
queue empty, and up to the window by each `wait()` that lasts longer.

Measured on an Apple M2 Ultra under a load of 7, with a job that does nothing, while a thread of the pool spins: the
round trip from a thread is 0.48 to 0.56 µs; from a task it is 0.94 to 1.18 µs, two hand-offs between threads, the
job to the pool and the task back to a looking worker, against 0.32 µs for Go's goroutine, which runs on the waiter's
own P and hands nothing to another thread. Past the window (under a load of 18), the wake of the pool's thread takes
11 to 46 µs and a waiting thread's own 1 to 17 µs more.

A job is one allocation, the job itself: a managed object holding the closure, the promise and what completes it,
under 800 bytes beside what `f` captures and the `T` it returns. The closure's destructor runs on the pool's thread
between the call's end and the wake, so what it costs (the free of a large capture, a destructor that waits) is paid
there, before the waiter resumes, where before it was paid by the collector's sweep; a destructor that throws ends the
program there. A `co_await` that suspends adds a node, the task's
entry on the job's list of waiters, and a task that goes back through the global queue (no worker looking, or none
free to take it) a node of that queue; one handed to a looking worker takes none. A call worth the pool blocks for
far longer than the round trip; a call shorter than it is cheaper on the worker.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the call: a callable with no arguments, run once on a thread of the pool |

## Return value

A [blocking_task](blocking_task/README.md)`<T>`, the handle of the job, `T` what `f` returns (`void` for nothing):
`co_await` it in a task, `wait()` for it on a thread, or give its `on_done` to a [select](select.md).

## Complexity

Constant: the job made and pushed on the pool's queue and, with no thread of the pool looking for work, the pool's
lock taken once to wake an idle thread or start one.

## Exceptions

- The call: what the move constructor of `F` throws, and `std::system_error` when the pool has no thread and cannot
  start one. Then `f` never runs, and nothing of the job is left behind. A pool that has a thread but cannot start
  another throws nothing: the job waits in the queue for a thread to free up, as at the cap.
- Carried out, by `co_await` or `wait()`: what `f` threw, rethrown. The end of the job throws nothing: a task it
  wakes while the workers are stopped and cannot be started (the system refuses a thread) is queued and runs at the
  workers' next start, as a task woken by a task's end is.

## Notes

`f` runs on a thread of the pool, not a worker: it may block, and it is not a coroutine, so it does not `co_await`; it
must not `wait()` for something only the jobs behind it in the queue would give. It may `spawn_blocking` another job,
which gets a thread of its own while the pool is under its cap. The pool never stops a job that runs: a job that is
to stop early is given the caller's [stop_token](stop_token/README.md) and looks at it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int legacy_lookup(int id) {  // a synchronous library: the call holds its thread
    this_thread::sleep_for(10ms);
    return id * 10;
}

async::task<int> lookup_all(int count) {
    vector<async::blocking_task<int>> calls;
    for (int id : range(count)) {
        calls.push_back(async::spawn_blocking([id] { return legacy_lookup(id); }));
    }
    int sum = 0;
    for (auto& call : calls) {
        sum += co_await call;  // suspended until the call returns, no thread held
    }
    co_return sum;
}

int main() {
    println("{}", async::spawn(lookup_all(20)).wait());
    println("{}", async::spawn_blocking([] { return legacy_lookup(7); }).wait());  // a thread waits
}
```

Output:

```text
1900
70
```

## See also

- [blocking_task](blocking_task/README.md): the handle
- [go_blocking](go_blocking.md): a blocking call with no handle, what it throws to on_unhandled
- [blocking_pool](blocking_pool/README.md): the threads, their cap and their idle time
- [readable](readable.md), [writable](writable.md): a wait for a descriptor that needs no thread at all, the better
  tool for a socket
- [promise](promise/README.md): what carries the result back
- [thread](../core/thread/README.md): a thread of the program's own
