[sgcl](../README.md) › [io](README.md)

# sgcl::io::operating_system

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<os_info, error> operating_system() noexcept;
}
```

Returns the operating system and the machine ([os_info](os_info.md)), what a program's "about" page and a bug report
name: on macOS "macOS" and the version `NSProcessInfo` gives (`operatingSystemVersion`), on Linux the `NAME` and
`VERSION_ID` of `/etc/os-release` (or `/usr/lib/os-release`); the kernel and the architecture from `uname(3)`.

## Parameters

None.

## Return value

The system, or the [error](error/README.md) of `uname`; the operation is `operating_system`.

## Complexity

Constant: a few calls to the system, or a read of os-release.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::os_info o = io::operating_system().value();
    println("{} {}, kernel {}, {}", o.name, o.version, o.kernel, o.architecture);
}
```

Sample output:

```text
macOS 26.5, kernel 25.5.0, arm64
```

## See also

- [logical_cores](logical_cores.md), [physical_cores](physical_cores.md), [memory](memory.md), [load_average](load_average.md), [uptime](uptime.md), [operating_system](operating_system.md): the machine and the system
- [hostname](hostname.md): the name of the host
