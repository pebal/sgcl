[sgcl](../README.md) › [io](README.md)

# sgcl::io::memory

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<memory_info, error> memory() noexcept;
}
```

Returns the memory of the machine now ([memory_info](memory_info.md)): on macOS `hw.memsize` and the counts of
`host_statistics64`, on Linux `MemTotal` and `MemAvailable` of `/proc/meminfo`. The collector's own limit of the heap is
apart ([collector](../core/collector/README.md#the-memory-limit)).

## Parameters

None.

## Return value

The memory, or the [error](error/README.md) of the call; the operation is `memory`.

## Complexity

Constant: a call to the system, or a read of `/proc/meminfo`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::memory_info m = io::memory().value();
    println("{} GiB, {} GiB available", m.total >> 30, m.available >> 30);
}
```

Sample output:

```text
16 GiB, 5 GiB available
```

## See also

- [logical_cores](logical_cores.md), [physical_cores](physical_cores.md), [memory](memory.md), [load_average](load_average.md), [uptime](uptime.md), [operating_system](operating_system.md): the machine and the system
