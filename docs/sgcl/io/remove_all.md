[sgcl](../README.md) › [io](README.md)

# sgcl::io::remove_all, async_remove_all

```cpp
#include <sgcl/io/fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> remove_all(string_view path) noexcept;                         // (1)
    async::task<expected<void, error>> async_remove_all(const string& path) noexcept;    // (2)
}
```

Removes the path and everything under it, `rm -rf`, Go's `os.RemoveAll`: everything that can be removed is, and the
first error met is the result. A symbolic link is removed, not followed, the path itself too when it ends in `/`
(`link/`, which the system would take for the link's target). Nothing at the path is no error, nor an entry
gone meanwhile, so the call is idempotent. A path whose last element is `.` or `..` is refused before anything is
removed, as Go refuses `.`: the system removes neither, and would refuse it only after everything under it was gone.

The tree is walked through the descriptors of its directories (`openat`, `unlinkat`), never by a path below the one
given, so no depth stops it: not `PATH_MAX`, not the stack of the thread (a level of the tree takes none), not the
limit of open files (the deepest 32 directories are held open, one above them is opened again from below through
`..` and checked to be the same directory; one moved away meanwhile ends the removal with `EBUSY`, nothing removed
elsewhere).

1. Waits on the calling thread.
2. The same as a task: the call runs on the [blocking pool](../async/spawn_blocking.md), so that a task holds no worker while the disk works.

## Parameters

| Parameter | Description |
|---|---|
| `path` | what to remove, with everything under it |

## Return value

Nothing, or the [error](error/README.md) of the first entry that could not be removed (the system's errno of that step:
`EACCES` for a file in a directory that may not be written, not the `ENOTEMPTY` of the directories above it, which
stay), or `std::errc::invalid_argument` for a path whose last element is `.` or `..`; the operation is `remove_all`
and the path `path`.

## Complexity

Linear in the number of entries under the path.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("build/obj/debug");
    io::write_file("build/obj/debug/main.o", "x");
    println("{}", io::remove_all("build").has_value());
    println("{} {}", io::exists("build"), io::remove_all("build").has_value());
}
```

Output:

```text
true
false true
```

## See also

- [remove](remove.md): one file or an empty directory
- [mkdir_all](mkdir_all.md): a tree made
