[sgcl](../README.md) › [io](README.md)

# sgcl::io::disk_usage, async_disk_usage

```cpp
#include <sgcl/io/fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<disk_space, error> disk_usage(string_view path) noexcept;                         // (1)
    async::task<expected<disk_space, error>> async_disk_usage(const string& path) noexcept;    // (2)
}
```

Returns the space of the file system the path is on ([disk_space](disk_space.md)), Python's `shutil.disk_usage`:
what a server checks before it takes an upload, a log rotation by free space. `statfs` on macOS, whose `statvfs`
has 32-bit counts; `statvfs` on Linux. The path may name any file or directory of the file system.

1. Waits on the calling thread.
2. The same as a task, on the [blocking pool](../async/spawn_blocking.md): a network volume may be slow to answer.

## Parameters

| Parameter | Description |
|---|---|
| `path` | a file or a directory on the file system |

## Return value

The space, or the [error](error/README.md) of the call (`is_not_found()` for a path that is not there); the operation
is `disk_usage` and the path the path given.

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::disk_space d = io::disk_usage(".").value();
    uint64_t upload = 512 << 20;
    println("{}", d.available > upload ? "room for the upload" : "no room");
    println("{}", d.used <= d.total);
    println("{}", io::disk_usage("/no/such/path").error().message());
}
```

Sample output:

```text
room for the upload
true
disk_usage /no/such/path: No such file or directory
```

## See also

- [disk_space](disk_space.md): the total, the used and the available
- [stat](stat.md): the size of a file
