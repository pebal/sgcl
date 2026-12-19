[sgcl](../README.md) › [io](README.md)

# sgcl::io::resource

```cpp
#include <sgcl/io/limits.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class resource {
        cpu_time, file_size, data, stack, core_file, resident_set,
        processes, open_files, locked_memory, address_space
    };
}
```

A resource of the process the system limits, as [get_limit](get_limit.md) reads its limits and
[set_limit](set_limit.md) sets them: the `RLIMIT_*` numbers of `getrlimit`, Go's `syscall.RLIMIT_*`, Python's
`resource.RLIMIT_*`, by name.

| Value | Description |
|---|---|
| `cpu_time` | `RLIMIT_CPU`: seconds of the processor; past the soft limit the process gets `SIGXCPU` |
| `file_size` | `RLIMIT_FSIZE`: the bytes of a file the process writes; a write past it fails with `EFBIG` |
| `data` | `RLIMIT_DATA`: the bytes of the data segment |
| `stack` | `RLIMIT_STACK`: the bytes of the main thread's stack |
| `core_file` | `RLIMIT_CORE`: the bytes of a core file; 0 writes none |
| `resident_set` | `RLIMIT_RSS`: resident bytes; on macOS the same number as `address_space` |
| `processes` | `RLIMIT_NPROC`: the processes of the user |
| `open_files` | `RLIMIT_NOFILE`: descriptors, one more than the highest number the process may open |
| `locked_memory` | `RLIMIT_MEMLOCK`: the bytes locked into memory |
| `address_space` | `RLIMIT_AS`: the bytes of virtual memory |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (io::resource r : {io::resource::open_files, io::resource::stack}) {
        io::resource_limit l = io::get_limit(r).value();
        println("{}", l.soft <= l.hard);
    }
}
```

Output:

```text
true
true
```

## See also

- [get_limit](get_limit.md), [set_limit](set_limit.md): the limits of a resource
- [resource_limit](resource_limit.md): a soft and a hard limit
