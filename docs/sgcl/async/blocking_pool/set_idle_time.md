[sgcl](../../README.md) › [async](../README.md) › [blocking_pool](README.md)

# sgcl::async::blocking_pool::set_idle_time

```cpp
static void set_idle_time(duration d);
```

Sets how long a thread of the pool that finds the queue empty waits parked for a job before it exits, over
`config::blocking_idle_milliseconds`. A thread reads it when it parks, so the threads parked at the call keep the time
they parked with; a thread woken by a job parks again with the time then set. A short time gives the threads back
soon after a burst of blocking calls; a long one keeps them for the next burst.

The time counts from the park and leaves the look for work before it as it is: the one thread of the pool that spins
looks at the queue for the runtime's spin window ([scheduler::set_worker_spin](../scheduler/set_worker_spin.md),
20 µs by default) and takes a job that comes in it with no wake through the kernel; a job that comes after the park
costs a wake of a parked thread through the kernel.

## Parameters

| Parameter | Description |
|---|---|
| `d` | the idle time |

## Return value

None.

## Complexity

Constant.

## Exceptions

`std::system_error` when the pool's lock cannot be taken, as `std::mutex::lock` reports it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::blocking_pool::set_idle_time(20ms);
    async::spawn_blocking([] { return 0; }).wait();
    async::blocking_pool::wait_idle();
    println("after the job: {} threads", async::blocking_pool::get_statistics().threads);
    this_thread::sleep_for(200ms);
    println("after the idle time: {} threads", async::blocking_pool::get_statistics().threads);
}
```

Output:

```text
after the job: 1 threads
after the idle time: 0 threads
```

## See also

- [idle_time](idle_time.md): the time now
- [set_threads](set_threads.md): the cap on the threads
- [sgcl::async::blocking_pool](README.md)
