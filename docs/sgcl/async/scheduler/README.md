[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::scheduler

```cpp
#include <sgcl/async/scheduler.h>   // or <sgcl/async.h>

namespace sgcl::async {
    struct scheduler;
}
```

`sgcl::async::scheduler` is the program's view of the pool that runs the [tasks](../task/README.md): worker threads,
one per core, each with a queue of its own of the coroutines ready to run, and one global queue behind them. There
is one scheduler per process, and every member is static. A coroutine is made ready by whoever it was waiting for:
[spawn](../spawn.md) puts a new task on a queue, a send on a [channel](../channel/README.md) makes the receiver that
waited ready, [yield](../yield.md) puts the running task at the back. Whoever makes a coroutine ready returns at
once; a worker runs it, on its own stack, to the coroutine's next suspension. On a worker, a task started by its
`co_await` and a task that ends with a coroutine awaiting it are not queued: the worker passes from one coroutine to
the other at once ([How it works](#how-it-works)). A coroutine that waits is nowhere: a frame on the managed heap
and a word on some list, no thread held, so a worker serves as many tasks as are ready, and a hundred thousand tasks
waiting on a channel cost their frames and nothing else.

The shape is Go's: a queue per worker with a *next* slot for the coroutine it wakes, a global queue behind them,
stealing between the workers, and a spin for work before a worker sleeps in the kernel
([How it works](#how-it-works)).

In the terms of Go: `spawn` is `go f()`, a task a goroutine, the workers the P's (`GOMAXPROCS` is
[set_workers](set_workers.md), `SGCL_WORKERS` in the environment), a channel between tasks the channel of
Go. What it is not: goroutines are stackful and preempted, tasks are stackless C++ coroutines (only the body of a
coroutine can suspend, a function it calls cannot) and cooperative (a task that computes for a second holds its
worker for a second).

## Rules

- A task on a worker waits with `co_await`: `co_await ch.receive()`, `co_await other_task`,
  `co_await async::yield()`. The blocking forms (`ch.receive().wait()`, `t.wait()`) park the worker's thread and take
  it from every other task; debug builds assert on a task's `wait()` from a worker
  ([Waiting operations](../README.md#waiting-operations)).
- A worker is a thread like any other to the collector: its stack is scanned, the frame it runs is held on it.
  Asleep in the kernel it is read only down to the stack pointer it published as it went to sleep: what deeper
  calls of the tasks it ran left below keeps nothing, however long it sleeps; the publication is a store as it
  sleeps and a store and a fence as it wakes.
  Before it looks for work a worker clears the dead part of its stack (4 KB in an optimized library, 64 KB at
  `-O0`; `SGCL_WORKER_STACK_CLEAR` sets it), where the frames of the task that just ran left words the
  collector's conservative scan would take for roots while the worker idles. It clears it again right before it
  sleeps in the kernel, after its look found nothing, with its own registers hidden for the sleep: the look and the
  last task left words just below the worker's loop, where the sleep's own frame lies. The second clear costs a
  zeroing of that size once per sleep, never per task (a ping-pong of tasks sleeps a few dozen times in millions
  of hops).
- The scheduler is started by the first enqueue (a [spawn](../spawn.md), the first wake of a waiting coroutine) and by
  [workers](workers.md), and stopped when the program ends or by [stop](stop.md); the workers are
  joined then, so a task that never suspends never lets the program end, as a thread would not. The next enqueue
  starts it again. A start whose worker thread the system refuses throws `std::system_error` and leaves the
  scheduler stopped: the workers made before it are joined without having run anything, and the frame whose
  enqueue started it is on the global queue already, for the next start. Plain memory a start needs (its lists, a
  worker thread's own) that the system refuses ends the program with one line on stderr, never a `std::bad_alloc`
  ([the memory limit](../../core/collector/README.md#the-memory-limit)).
- The queues live in managed objects the scheduler owns, and stay across a stop: a frame made ready while the
  workers are being joined (a promise set from a callback, a send from a plain thread) is queued and runs at the
  next start. A frame on a queue is held by the queue's word, and while it runs by the worker; a slot a frame was
  taken from is cleared, so a ring holds no frame but the ones queued on it. A start makes the queue and the rings
  it lacks before it takes the lock of the start and the stop, which the collector's sweep may take too: a
  destructor it runs that wakes a task while the workers are stopped starts them.
- The number of workers is the program's ([set_workers](set_workers.md)), else the environment's
  (`SGCL_WORKERS`, read once when the scheduler first starts, as Go reads `GOMAXPROCS`), else the build's
  (`config::workers`, `-DSGCL_WORKERS`); 0 in any of them is the hardware concurrency, and there are at most 64.
- The spin, how long a worker with nothing to run looks for work before it sleeps, is the program's
  ([set_worker_spin](set_worker_spin.md)), else `SGCL_WORKER_SPIN_US` (read once in the process, at the first start
  or the [blocking pool](../blocking_pool/README.md)'s first use), else `config::worker_spin_microseconds` (20 µs);
  the threads of the blocking pool and a thread's wait for one of its jobs spin the same window. A value of the
  environment that does not read (`SGCL_WORKERS=abc`) is ignored with one line on stderr, and the default taken;
  nothing of these settings is read on a task's path.
- [stop](stop.md) and [set_workers](set_workers.md) join the workers: never from a task (debug
  builds assert). A program changes them at a quiet moment.
- A task is cooperative: one that never suspends holds its worker until it does. A worker takes from the global
  queue once in 61 turns even while its own ring has work, so that the tasks there are not starved by a busy ring.
- A chain of awaits runs on a fixed stack where the compiler lowers the transfer between coroutines to a tail call,
  as clang does (measured on arm64): a task that awaits a task that awaits another, a hundred thousand deep, takes
  no more of its worker's stack than one. A compiler that does not lower it so (GCC at `-O0`) nests one frame of the
  worker's stack for each transfer; after 64 transfers since the worker's loop last resumed a coroutine the next one
  is not made, and the coroutine goes to the worker's next slot, from which the loop resumes it. So a chain of awaits
  takes at most 64 of those frames on any compiler.

## How it works

A task nobody started yet starts at once on the worker of the coroutine that awaits it by `co_await`, and a task
that ends with a coroutine awaiting it goes on in that coroutine at once: the worker passes from one coroutine to
the other by a symmetric transfer (the suspending coroutine's resume ends in a tail call to the other's), with no
queue, no slot and, where the compiler lowers it to a tail call, no growth of the stack (the Rules above give the
bound where it does not). A transfer is made only on a worker whose loop runs the coroutine at its
outermost level — not inside a coroutine resumed by hand ([resume](../task/resume.md)), not on a thread outside the
pool, not while the worker hands out the reactor's events — and when neither coroutine is on an
[executor](../executor/README.md) or a [strand](../strand/README.md); otherwise the coroutine is made ready as any
other: into the next slot on a worker, onto the executor's queue, handed over from a thread.

A worker that makes a coroutine ready puts it on its own queue, and the one it wakes (a receiver served by a send,
the reader or the writer at the other end of a connection in memory, a [promise](../promise/README.md) set) into its
next slot, to run as soon as the current coroutine suspends, on the same core, with the cache warm: the rendezvous
of two tasks never leaves the worker. The next slot is left to these wakes, since the starts and the ends of the
tasks a coroutine awaits take none of it: in a ping-pong of two tasks it holds one coroutine at a time, and both
tasks stay on one worker. A worker with nothing of its own takes from the global queue, then steals half of another
worker's queue; one that finds nothing looks for the spin time ([set_worker_spin](set_worker_spin.md)) and sleeps in
the kernel. A worker is woken by an enqueue only when none is looking and one sleeps, and a looking worker that
finds work wakes the next sleeper, so that one looks while work keeps coming and none burns a core when it does not;
a coroutine handed over from a thread and a task the reactor's queue gives have rules of their own (below).

Runs of the next slot and transfers in a row are counted together. After 61 of them the worker gives its ring and
the global queue a turn when one of them holds a coroutine: the coroutine it would have run next goes to the end of
its ring. When both are empty, the count starts again and the chain goes on. So a coroutine waiting on the ring waits
at most 61 hand-overs of a busy worker, and a ping-pong with nothing else to run is not broken up for a turn nobody
waits for. The global queue is taken once in 61 runs of the worker's loop, and each run may hand over up to 61 times:
a coroutine there waits for that turn, about 3 600 hand-overs of a worker running a loop of `co_await`. The transfers
made since the loop last resumed a coroutine are counted apart, for the stack: at 64 the next one is not made, and
the coroutine goes to the worker's next slot, from which the loop resumes it. With clang, which lowers the transfer
to a tail call, that is a pass through the loop every 64 transfers (every 32 awaits of a loop of `co_await`), with no
cost the measurements show. The reactor's events and a coroutine handed over from another thread are read when the
worker looks for work.

A coroutine made ready on a thread that is not a worker (a thread of the program that sends on a channel, sets a
promise or spawns a task, a thread of the [blocking pool](../blocking_pool/README.md) at the end of a job, the
timers' thread, the reactor's thread on Linux) is handed to a worker that looks for work, while one does: to the
worker that ran it last when that one looks, so that it resumes on the core that ran it, else to one of at most 8
other workers that are awake and look. A worker has a slot for one coroutine handed so, reads it between its looks
at the queues and takes what it holds as it stops looking, so a coroutine handed to it always runs, through a
[stop](stop.md) too. The hand-over costs the thread a look at how many workers look and at the coroutine's frame,
the flags of at most 9 workers and, for each whose flag is up, one attempt at the lock of its slot: no allocation,
and no wake through the kernel. The thread never waits for that lock: a slot whose lock is held (another thread
handing a coroutine into it, or the worker taking what it holds) is passed over, as a full one is, so that
any number of threads waking tasks at once never queue on one worker's slot. The
worker takes the coroutine as it takes its next slot: when it was the last one looking, it wakes no other worker for
it, unless it sees more work waiting (on the global queue, in the queue of an awake worker) or, where the workers
watch the reactor's queue themselves (macOS, FreeBSD), that queue with nobody watching it. A worker that was looking
already and takes a coroutine from the global queue counts it the same way. Measured on an Apple M2 Ultra under a
load of 7, a thread that wakes a task through a channel and spins on its answer takes 0.49 to 0.69 µs a round.

With no worker looking, or none of those looked at free to take it, the coroutine goes on the global queue, and when
no worker looks one sleeping worker is woken through the kernel. The worker woken for it wakes the next sleeper as it
finds it, as a looking worker that finds work does, so that an event that finds the whole pool asleep still leaves a
worker looking behind it. A coroutine handed to a worker is run by that worker alone: when the system takes the
worker off its core, the coroutine waits for it, where one on the global queue goes to whichever worker comes first,
so on a machine with more threads ready than cores a wake from a thread may take longer in wall time than through
the global queue.

Where the workers watch the reactor's queue themselves (macOS, FreeBSD), a worker that looks reads that queue right
after the global queue, before it steals from the other workers' queues: the event a task's write brings to the
other end of a connection in the same process is there. A task this read gives the worker wakes no other worker,
unless the worker sees more work waiting (the other tasks of the same events, on the global queue; the queue of an
awake worker). The place at the reactor's queue it gives up stays free for the next worker that looks, most often
itself once the task suspends, and the reactor's thread is told of it when it is not watching that place. So a
ping-pong over a connection between two tasks of the program runs on one worker, as Go's runs on one thread, and its
hops cost no wake of another worker and no system call for one: a second worker woken to look would take the next
event of the same exchange while the first runs, and each would look while the other ran. Measured on an Apple M2
Ultra under a load of 20, 15 000 round trips of 64 bytes each way over TCP on the loopback take 0.23 s of the
process's processor time, about half of the 0.42 s the same rounds take with a worker woken to look for every task
(Go: 0.21 s), and 18.9 µs a round trip against 19.7 (Go: 19.1). Two limits come with it, and one answer to both.
While the only worker that runs runs a long task and the others sleep, an event of another descriptor waits for the
reactor's thread, which looks at the free place every millisecond and takes it once a look finds that no worker has
read the queue since the look before: one or two of those periods, then its wait in the kernel and the wake of a
sleeping worker, 1.2 to 2.5 ms in all, and longer when the system runs that thread late, up to the end of the
running task (a task of 10 ms under a load of 22 to 43: a median of 1.8 to 2.1 ms, one event in a hundred waiting 8
to 10 ms; Go's monitor polls the network after 10 ms). On a machine with more threads ready than cores the one
worker of the exchange is taken off its core now and then, and until it comes back nobody takes the next event,
where two workers would overlap: 1.4 to 3 times slower than two under a load of 30 to 48. The answer: when a worker
is found to have been away — the reactor's thread took the free place because no worker read the queue for a period,
or a worker's run of the task its read gave it, or its look past the spin, lasted more than half a millisecond — a
task the read gives a worker wakes a sleeping worker to look, as every found task did before, for 100 ms after it.
So the exchange runs on two workers while the stalls go on, and on one again 100 ms after the last. The first limit
is then paid only by a long task that starts 100 ms or more after a worker was last found away: one that comes
sooner finds a worker looking beside it, and an event of another descriptor is taken at once (a task of 10 ms after
every 200 hops of a ping-pong, an event 50 µs into it: a median of 8 to 10 µs, as with a worker woken for every
task, where without the answer it waited 1.7 to 1.9 ms; one task of 40 waited 1.0 to 1.4 ms). The cost on the path
is two reads of the processor's counter a hop, no system call and no allocation. Measured under a load of 34 to 43
(processes spinning beside the 24 cores): 16.7 to 17.6 µs a round trip, against 17.3 to 18.1 with a worker woken for
every task, 40.8 serial on one worker and 35.1 to 36.1 for Go, at 0.30 to 0.32 s of processor time against 0.35 to
0.36. On Linux the reactor's thread reads the kernel's queue (epoll) and hands each event to a worker as any thread
outside the pool does (above).

## Member types

| Type | Definition |
|---|---|
| [statistics](../scheduler-statistics.md) | the queues and the workers as they are, what `get_statistics` returns |

## Member functions

#### Observers

| Function | Description |
|---|---|
| [workers](workers.md) | the number of workers; starts the scheduler (static) |
| [worker_spin](worker_spin.md) | how long a worker looks for work before it sleeps (static) |
| [on_worker](on_worker.md) | checks whether the calling thread is a worker (static) |
| [get_statistics](get_statistics.md) | the queues and the workers as they are (static) |

#### Modifiers

| Function | Description |
|---|---|
| [set_workers](set_workers.md) | sets the number of workers (static) |
| [set_worker_spin](set_worker_spin.md) | sets how long a worker looks for work before it sleeps (static) |

#### Operations

| Function | Description |
|---|---|
| [stop](stop.md) | joins the workers, and stops the timers, the reactor and the blocking pool (static) |

## Complexity

Making a coroutine ready is constant: on a worker a store into its ring (a ring of 256; a full one spills to the
global queue) or into its next slot, from another thread a hand-over into the slot of a worker that looks or a
push on the global queue, and a wake through the kernel only when no worker is looking and one sleeps. A resume
is a call. A `co_await` of a task nobody started and the end of a task a coroutine awaits are a tail call on a
worker, with no push. A coroutine that waits costs its frame and nothing else.

Since an await of a task is two tail calls with no queue, a loop of `co_await` of tasks that end at once takes about
a tenth of the time Go takes for a goroutine and a channel doing the same, and since both tasks of a ping-pong stay
on one worker, a round trip of 64 bytes between two tasks over a connection in memory takes about two thirds of the
time of Go's `net.Pipe`, with all workers as with one.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Producers send jobs on one channel, workers turn each into a result on
// another, one task sums the results. Nothing here is a thread: every wait
// is a co_await, and the scheduler's workers run whichever task is ready.
struct Job {
    int id;
};

async::task<> producer(async::channel<tracked_ptr<Job>> jobs, int from, int count) {
    for (int i : range(count)) {
        co_await jobs.send(make_tracked<Job>(from + i));  // suspends while jobs is full
    }
}

async::task<> worker(async::channel<tracked_ptr<Job>> jobs, async::channel<int> results) {
    while (auto job = co_await jobs.receive()) {  // suspends while jobs is empty
        co_await results.send((*job)->id * 2);
    }
}

async::task<long> summer(async::channel<int> results) {
    long sum = 0;
    while (auto r = co_await results.receive()) {
        sum += *r;
    }
    co_return sum;
}

int main() {
    async::channel<tracked_ptr<Job>> jobs(8);
    async::channel<int> results(8);
    vector<async::task<>> producers, workers;
    for (int p : range(4)) {
        producers.push_back(async::spawn(producer(jobs, p * 100, 100)));
    }
    for (int w : range(3)) {
        workers.push_back(async::spawn(worker(jobs, results)));
    }
    auto sum = async::spawn(summer(results));
    for (auto& p : producers) {
        p.wait();  // this thread waits; the tasks run on the workers
    }
    jobs.close();  // the workers' loops end
    for (auto& w : workers) {
        w.wait();
    }
    results.close();  // the summer's loop ends
    println("{}", sum.wait());
}
```

Output:

```text
159600
```

## See also

- [task](../task/README.md), [spawn](../spawn.md), [go](../go.md): what the scheduler runs, and how it gets there
- [yield](../yield.md): to the back of the queue
- [executor](../executor/README.md), [strand](../strand/README.md): a task on a thread of the program's choosing, or one at a time
- [spawn_blocking](../spawn_blocking.md): a blocking call off the workers
- [coroutine](../../core/coroutine.md): the frames on the managed heap
- [README: Coroutines](../README.md#coroutines)
