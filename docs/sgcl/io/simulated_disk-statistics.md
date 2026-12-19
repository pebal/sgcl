[sgcl](../README.md) › [io](README.md) › [simulated_disk](simulated_disk/README.md) › statistics

# sgcl::io::simulated_disk::statistics

```cpp
#include <sgcl/io/simulated_disk.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class simulated_disk {
    public:
        struct statistics {
            uint64_t files = 0;
            uint64_t bytes = 0;
            uint64_t reads = 0;
            uint64_t writes = 0;
            uint64_t syncs = 0;
            uint64_t faults = 0;
            uint64_t crashes = 0;
            uint64_t lost_writes = 0;
            uint64_t torn_writes = 0;
        };
    };
}
```

`sgcl::io::simulated_disk::statistics` is what [get_statistics](simulated_disk/get_statistics.md) answers: the files
and bytes on a [simulated disk](simulated_disk/README.md) now, and the counts of what happened on it since it was made.

## Member objects

| Member | Description |
|---|---|
| `files` | regular files with a name now |
| `bytes` | the bytes in them |
| `reads` | reads made |
| `writes` | writes made |
| `syncs` | syncs, sync_data and barriers made |
| `faults` | faults injected: a rate's or a simulation's point |
| `crashes` | crashes of either kind |
| `lost_writes` | pending writes a power loss or a failed sync dropped |
| `torn_writes` | writes a power loss kept in part |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk({.read_error = 1.0});
    disk.add_file("/f", "data");
    disk.install();
    io::read_text("/f");
    println("{} fault", disk.get_statistics().faults);
}
```

Output:

```text
1 fault
```

## See also

- [simulated_disk](simulated_disk/README.md)
