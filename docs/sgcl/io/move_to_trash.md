[sgcl](../README.md) › [io](README.md)

# sgcl::io::move_to_trash

```cpp
#include <sgcl/io/desktop.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> move_to_trash(string_view path) noexcept;
}
```

Moves a file or a directory to the user's trash, from which the user can put it back, rather than removing it for good:
Qt's `QFile::moveToTrash`, what a desktop application's "Delete" does. On macOS through `NSFileManager`'s
`trashItemAtURL`, so that Finder's "Put Back" knows where it came from; on Linux by the freedesktop.org Trash
specification: the home trash (`$XDG_DATA_HOME/Trash`) when the file is on its device, else the trash at the top of the
file's mount (`.Trash/$uid` under a shared `.Trash` with the sticky bit, else `.Trash-$uid`), a `.trashinfo` with the
original path and the date beside it, a number added to a name the trash has already. A directory goes whole. A trash at
the top of a mount, which other users reach too, is used only when it and its `files` and `info` are directories of the
user's own, not links, that neither the group nor the others may write to, each checked before anything is made in
it: another user may have made it first, as a link to a place of theirs or a directory they can write to. A read
permission is allowed, since a FAT or exFAT mount shows every directory as `0755`.

The trash is the real file system's. Where a [simulated disk](simulated_disk/README.md) is installed, or in a run of
[sgcl::sim](../sim/README.md) on a machine's task, the path names the disk's file. The call is then refused with
`ENOTSUP` before the system is asked, so the host's file of that name is never touched. In a run it also fails the run
with `failure_kind::escape`.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file or the directory |

## Return value

The path the item has in the trash (`~/.Trash/report.txt`), or the [error](error/README.md), its operation
`move_to_trash`: the `errno` of `lstat` for a path that is not there, `EACCES`, `ENOTSUP` for a volume without a trash
(a network share on macOS), `ENOTSUP` too when the program runs without Foundation (the library links it on macOS) and
on a simulated disk; on Linux [errc::insecure_path](errc.md) for a `.Trash-$uid` at the top of the mount that is not
the user's own, as above.

## Complexity

Constant: a rename, and on Linux the info file written first.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("draft.txt", "an old draft");
    auto trashed = io::move_to_trash("draft.txt");
    if (!trashed) {
        println("{}", trashed.error().message());
        return 1;
    }
    println("{}", io::exists("draft.txt"));
    io::remove(*trashed);  // this example's own file out of the trash again
}
```

Output:

```text
false
```

## See also

- [remove](remove.md), [remove_all](remove_all.md): for good
- [launch](launch.md), [reveal](reveal.md)
