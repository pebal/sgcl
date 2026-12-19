[sgcl](../../README.md) › [core](../README.md) › [collector](README.md)

# sgcl::collector::terminate

```cpp
static void terminate() noexcept;
```

Stops the collector: the current cycle finishes, cycles run until nothing dies any more (the objects still
reachable are not destroyed), at most 32 of them, the helper threads and the collector thread exit, and the call
returns. The bound is for threads that are still running and making garbage (detached ones, a library's): what they
make after the last cycle is not destroyed.

After it no cycle runs: objects are still allocated and destroyed through `unique_ptr`, tracked garbage stays until
the process exits, and `force_collect(true)` returns `false`.

## Parameters

None.

## Return value

None.

## Complexity

The time of the cycles until nothing dies any more, 32 cycles at most.

## Exceptions

None.

## Notes

Optional: a program may simply end. The main thread's exit stops the collector the same way, before the static
destructors run, and those may still use the library (a global `unique_ptr`'s object making objects in its
destructor), since the main thread's registration is never undone.

The main thread is the one the system names so (on macOS the thread `pthread_main_np` answers for, on Linux the
thread whose id is the process's, on Windows the process's thread created first), not the thread that loaded the
library: a shared library loaded by `dlopen` from another thread outlives that thread, and its collector runs on
after the thread ends. A main thread that ends by `pthread_exit` while other threads run still stops the collector at
its end, and those threads go on without cycles, as after this call.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    tracked_ptr kept = make_tracked<int>(1);
    collector::terminate();  // the collector's threads are gone from here on

    tracked_ptr later = make_tracked<int>(2);  // allocation goes on
    println("{} {}", *kept + *later, collector::force_collect(true));
}
```

Output:

```text
3 false
```

## See also

- [force_collect](force_collect.md): returns `false` once the collector is terminating
- [sgcl::collector](README.md)
