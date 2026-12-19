[sgcl](../../README.md) › [async](../README.md) › [scheduler](README.md)

# sgcl::async::scheduler::set_worker_spin

```cpp
static void set_worker_spin(duration d) noexcept;
```

Sets how long a worker with nothing to run looks for work before it sleeps in the kernel, over
`SGCL_WORKER_SPIN_US` and `config::worker_spin_microseconds` (20 µs). A task made ready within that window costs no
wake through the kernel; a longer spin buys that for a busy program with cores it does not need for anything else.
The setting applies at once, with the workers running or not, and to the other spins of the runtime: the thread of
an [executor](../executor/README.md), which spins as long before it parks; a thread of the
[blocking pool](../blocking_pool/README.md) that has run its jobs, one at a time, which looks as long for the next
before it parks; and a thread's wait for a job of the pool ([blocking_task::wait](../blocking_task/wait.md),
[result](../blocking_task/result.md)), which spins as long on the job's end before it blocks. 0 turns all of them
off: a thread with nothing to do then sleeps at once, and every hand-off to it is a wake through the kernel.

## Parameters

| Parameter | Description |
|---|---|
| `d` | the time to look; kept in whole microseconds, a negative one as zero |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    println("{}", async::scheduler::worker_spin());
    async::scheduler::set_worker_spin(100us);
    println("{}", async::scheduler::worker_spin());
    async::scheduler::set_worker_spin(0s);  // straight to sleep
    println("{}", async::scheduler::worker_spin());
}
```

Output:

```text
20µs
100µs
0s
```

## See also

- [worker_spin](worker_spin.md): the time now
- [set_workers](set_workers.md): the number of workers
- [sgcl::async::scheduler](README.md)
