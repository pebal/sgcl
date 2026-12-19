[sgcl](../README.md) › [io](README.md)

# sgcl::io::umask

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    permissions umask(permissions mask) noexcept;
}
```

Sets the mask of the [permissions](permissions.md) a new file or directory is made without, and returns the mask
before: `umask(2)`, Go's `syscall.Umask`, Python's `os.umask`. A file [created](create.md) with `0666` under a mask
of `022` gets `0644`. Only the bits of `0777` are taken. The mask is the process's, shared by every thread, and
inherited by the children; the system has no call that reads it without setting it.

## Parameters

| Parameter | Description |
|---|---|
| `mask` | the new mask |

## Return value

The mask before the call (`permissions::none` on Windows, which has none).

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::permissions before = io::umask(io::permissions(077));
    io::write_file("private.txt", "secret");
    println("{:o}", unsigned(io::stat("private.txt")->mode & io::permissions::all));
    io::umask(before);
}
```

Output:

```text
600
```

## See also

- [chmod](chmod.md): the permissions of a file that exists
- [permissions](permissions.md)
