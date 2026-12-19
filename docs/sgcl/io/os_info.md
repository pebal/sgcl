[sgcl](../README.md) › [io](README.md)

# sgcl::io::os_info

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct os_info {
        string name;
        string version;
        string kernel;
        string architecture;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::os_info` is the operating system and the machine, as [operating_system](operating_system.md) reads them,
Python's `platform`: the system's name and version as its user knows them, the kernel's release and the machine's
architecture as `uname` gives them.

## Member objects

| Field | Description |
|---|---|
| `name` | "macOS"; on Linux the distribution's `NAME` of os-release(5) ("Ubuntu"), "Linux" without one |
| `version` | the system's version: "26.5"; the distribution's `VERSION_ID`, empty when it has none |
| `kernel` | the kernel's release, `uname -r`: "25.5.0", "6.8.0-45-generic" |
| `architecture` | the machine, `uname -m`: "arm64", "x86_64", "aarch64" |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::os_info o = {.name = "macOS", .version = "26.5", .kernel = "25.5.0", .architecture = "arm64"};
    println("{} {} ({})", o.name, o.version, o.architecture);
}
```

Output:

```text
macOS 26.5 (arm64)
```

## See also

- [operating_system](operating_system.md)
