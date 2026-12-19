[sgcl](../README.md) › [io](README.md)

# sgcl::io::physical_cores

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    unsigned physical_cores() noexcept;
}
```

Returns the physical cores of the machine: `hw.physicalcpu` on macOS, on Linux the distinct pairs of package and core of
`/sys/devices/system/cpu/cpu*/topology`; where the system does not say, [logical_cores](logical_cores.md). Fewer than
the logical cores on a processor with two threads a core. At least 1.

## Parameters

None.

## Return value

The number of physical cores.

## Complexity

Constant on macOS; linear in the processors on Linux (two files read for each); at the first call only, the count kept
for the process.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::physical_cores() <= io::logical_cores());
}
```

Output:

```text
true
```

## See also

- [logical_cores](logical_cores.md), [physical_cores](physical_cores.md), [memory](memory.md), [load_average](load_average.md), [uptime](uptime.md), [operating_system](operating_system.md): the machine and the system
