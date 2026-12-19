[sgcl](../README.md) › [io](README.md)

# sgcl::io::load_average

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<load_info, error> load_average() noexcept;
}
```

Returns the load average of the system ([load_info](load_info.md)), `getloadavg(3)`, Python's `os.getloadavg`.

## Parameters

None.

## Return value

The load, or the [error](error/README.md) `std::errc::not_supported` when the system gives none; the operation is
`load_average`.

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::load_info l = io::load_average().value();
    println("{:.2f} {:.2f} {:.2f}", l.one, l.five, l.fifteen);
}
```

Sample output:

```text
2.31 2.05 1.87
```

## See also

- [logical_cores](logical_cores.md), [physical_cores](physical_cores.md), [memory](memory.md), [load_average](load_average.md), [uptime](uptime.md), [operating_system](operating_system.md): the machine and the system
