[sgcl](../README.md) › [io](README.md)

# sgcl::io::disk_space

```cpp
#include <sgcl/io/fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct disk_space {
        uint64_t total = 0;
        uint64_t used = 0;
        uint64_t available = 0;

        friend bool operator==(const disk_space&, const disk_space&) noexcept = default;
    };
}
```

`sgcl::io::disk_space` is the space of a file system in bytes, as [disk_usage](disk_usage.md) reads it, Python's
`shutil.disk_usage` result. `available` is what a process without privileges can still write; the blocks the
system keeps for the superuser count as used, so `used + available` is less than `total` on a file system that
keeps a reserve. Compared field by field.

## Member objects

| Field | Description |
|---|---|
| `total` | the bytes of the file system |
| `used` | the bytes not free: the files and the system's reserve |
| `available` | the bytes a process without privileges can still write (Python's `free`) |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::disk_space d = {.total = 1000, .used = 400, .available = 550};
    println("{}% used, {} reserved", d.used * 100 / d.total, d.total - d.used - d.available);
}
```

Output:

```text
40% used, 50 reserved
```

## See also

- [disk_usage](disk_usage.md): the space of the file system of a path
