[sgcl](../README.md) › [io](README.md)

# sgcl::io::crash_kind

```cpp
#include <sgcl/io/crash_kind.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class crash_kind : uint8_t { process, power };
}
```

What a simulated crash takes down: a [disk](simulated_disk/crash.md)'s, a
[host](../net/simulated_network-host/crash.md)'s, a [machine](../sim/machine/crash.md)'s.

| Value | Description |
|---|---|
| `process` | the program dies, the system stays up: every completed write stays (the page cache is the kernel's), the sockets are closed as at a process's end |
| `power` | the machine loses power: only what was made durable stays, and a seeded part of the rest; the host goes silent |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk;
    disk.install();
    io::write_file("/f", "unsynced");
    disk.crash(io::crash_kind::process);
    println("{}", *io::read_text("/f"));
}
```

Output:

```text
unsynced
```

## See also

- [simulated_disk::crash](simulated_disk/crash.md)
