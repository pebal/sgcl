[sgcl](../../README.md) › [async](../README.md) › [scheduler](README.md)

# sgcl::async::scheduler::stop

```cpp
static void stop();
```

Joins the workers, for a program that wants its threads gone at a point of its own. The
[blocking pool](../blocking_pool/README.md), the timer thread and the [reactor](../readable.md) are stopped first, in
that order, those of them that were started: the jobs queued on the pool run to their end while the timers, the reactor
and the workers still run (a job may wait for a timer, an I/O or a task), and the waits still registered with the
reactor end with nothing (their events set). The workers then run what is ready and leave; a task that never suspends
holds the stop, as it would hold the end of the program. The end of the program stops the same threads, for good:
the blocking pool first, then the workers, the timer thread and the reactor, waking none of the reactor's waits
([async](../README.md#coroutines)).

## How it works

The queues stay. A frame made ready while the workers are being joined (a promise set from a callback, a send from a
plain thread) is queued, and runs at the next start; a task suspended at the stop stays suspended until something makes
it ready. The next enqueue, a [spawn](../spawn.md) or a wake, starts the scheduler again, and the next wait on a timer,
on the reactor or on the pool starts that again.

A timer still in its heap when the stop reaches the timer thread waits there, as one not yet due does, until the next
timer armed starts the thread again, which fires it. A timer that another thread arms from then on (a plain thread's
[sleep](../sleep.md), [after](../after.md), [at](../at.md) or [timeout](../timeout.md), a job of the blocking pool, an
insert or a reset of a [delay_queue](../delay_queue/README.md) that moves its timer earlier) starts the thread again,
since nothing else would fire it: one armed while the stop joins the thread, at the end of that join, so that the stop
returns with the timer thread running and the timer fires at its time. A stop during whose join no such timer is armed
starts no thread. A timer that a task still running on a worker arms during the stop, the join included, starts no
timer thread, so that such a task does not leave one running after the stop: the timer waits, and the workers' next
start starts the timer thread again, which fires it (the end of the stop does, when another thread has started the
workers again by then). A task that blocks its worker on a timer (`sleep(d).wait()` on a worker, which the pages
forbid) holds the stop until another thread arms a timer; a job of the blocking pool that waits on such a worker holds
it the same way, since the pool is stopped first. Two stops at once, from two threads, join the timer thread once: the
second waits for the first's join to end instead of joining it again.

## Parameters

None.

## Return value

None.

## Complexity

The join of every worker and of the threads of the timers, the reactor and the pool, and the start of the timer thread
again when another thread armed a timer during its join.

## Exceptions

`std::system_error` when a thread cannot be joined, as `std::thread::join` reports it. A timer thread that the system
refuses to start again at the end of the join (the process at its limit of threads) throws nothing from the stop: the
timer waits in its heap until the next timer armed starts the thread, and a start refused again is reported by that
arm as its page says.

## Notes

The call joins the workers, so it is never made from a task: debug builds assert. A program stops the scheduler
when nothing runs. On macOS and the BSDs a worker waking another, or registering a descriptor, while the stop closes
the event queue may reach the queue's number once more after it was closed: the call fails, or at worst one other
event queue given that number wakes once for nothing. From a static destructor after the end of the program has stopped the runtime, the call does
nothing.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> answer() {
    co_return 42;
}

int main() {
    async::scheduler::set_workers(2);
    println("{}", async::spawn(answer()).wait());
    async::scheduler::stop();
    println("after the stop: {} workers", async::scheduler::get_statistics().workers);

    println("{}", async::spawn(answer()).wait());  // started again
    println("after the spawn: {} workers", async::scheduler::get_statistics().workers);
}
```

Output:

```text
42
after the stop: 0 workers
42
after the spawn: 2 workers
```

## See also

- [set_workers](set_workers.md): stops and starts the workers with another number
- [blocking_pool::stop](../blocking_pool/stop.md): the blocking pool alone
- [sgcl::async::scheduler](README.md)
