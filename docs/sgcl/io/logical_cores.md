[sgcl](../README.md) › [io](README.md)

# sgcl::io::logical_cores

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    unsigned logical_cores() noexcept;
}
```

Returns the processors the process may run on, Go's `runtime.NumCPU`: on Linux those of its affinity
(`sched_getaffinity`), which a container's cpuset or `taskset` narrows; on macOS `hw.logicalcpu`. What a program sizes a
pool of threads by. At least 1. Counted at the first call and kept, as Go counts at the start: an affinity changed
later is not seen.

## How it works

The first call counts the cores with one call to the system and keeps the count in a word of the library. Every
later call reads that word and returns it: no system call, no lock, no allocation. Threads whose first calls meet
may each count once, and they find the same number.

## Parameters

None.

## Return value

The number of cores.

## Complexity

Constant: one call to the system, at the first call.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} cores, {} physical", io::logical_cores(), io::physical_cores());
}
```

Sample output:

```text
8 cores, 8 physical
```

## See also

- [logical_cores](logical_cores.md), [physical_cores](physical_cores.md), [memory](memory.md), [load_average](load_average.md), [uptime](uptime.md), [operating_system](operating_system.md): the machine and the system
