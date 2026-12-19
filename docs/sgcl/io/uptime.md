[sgcl](../README.md) › [io](README.md)

# sgcl::io::uptime

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<duration, error> uptime() noexcept;
}
```

Returns the time since the system started, its sleep included: on macOS from `kern.boottime` (sysctl(3)), on Linux
`CLOCK_BOOTTIME`.

## Parameters

None.

## Return value

The time, a [duration](../core/duration/README.md), or the [error](error/README.md) of the call; the operation is
`uptime`.

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    duration up = io::uptime().value();
    println("up {:.1f} hours", up.hours());
}
```

Sample output:

```text
up 78.3 hours
```

## See also

- [logical_cores](logical_cores.md), [physical_cores](physical_cores.md), [memory](memory.md), [load_average](load_average.md), [uptime](uptime.md), [operating_system](operating_system.md): the machine and the system
