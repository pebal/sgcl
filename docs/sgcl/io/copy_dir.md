[sgcl](../README.md) › [io](README.md)

# sgcl::io::copy_dir, async_copy_dir

```cpp
#include <sgcl/io/fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> copy_dir(string_view from, string_view to,                           // (1)
                                   const copy_dir_options& o = {}) noexcept;
    async::task<expected<void, error>> async_copy_dir(const string& from, const string& to,    // (2)
                                                      copy_dir_options o = {}) noexcept;
}
```

Copies the directory `from` and everything under it to `to`: Go's `os.CopyFS`, Python's `shutil.copytree`. The
directories and the regular files get their permission bits, as they are (the umask is not applied, as `copytree`
applies none), and their access and modification times, a directory's set after its contents; a symbolic link is
made again as a link with its target's text ([copy_dir_options](copy_dir_options.md) `follow_links`: copied as what
it points to). The copy belongs to the caller, as `cp -R` without `-p` makes it: owners, extended attributes and
ACLs are not copied, and so neither are the set-user-id and set-group-id bits, which on a copy the caller owns
would run another user's program as the caller (a directory keeps its sticky bit, which only narrows who may
delete in it). With `follow_links`, a link to a directory being copied (`loop -> .`, `up -> ..`) stops the copy with
`ELOOP` at once, before a copy of the tree inside itself is begun. A
directory at `to` that exists is merged into; a file at a path of the copy stops it with `EEXIST` unless
`overwrite`. A read-only directory is copied too: it is written while open to its owner and given its mode after.
A special file (a FIFO, a socket, a device) stops the copy with `ENOTSUP` naming it, never skipped quietly; so does
a path of the tree longer than the system takes (`PATH_MAX`), with `ENAMETOOLONG`. The first error stops the copy;
what was copied stays, as `cp`, Go and Python leave it.

1. Waits on the calling thread.
2. The same as a task, on the [blocking pool](../async/spawn_blocking.md).

## How it works

On macOS a destination that does not exist is made by `clonefile(2)` where the volume can (APFS): the whole tree
in one call, copy-on-write, its blocks shared until either side writes, with the modes (without the set-id bits),
the times and the links as the walk would make them. The directories of the source are listed once before the
clone, and each gets its times again on the copy after it. A destination that exists, another volume, a volume
without clones and `follow_links` take the walk, which copies every file's bytes: a copy into a new path on one
APFS volume is the cheap one.

The walk goes down the tree without recursion, keeping the listings of the directories on its path. A directory of
the source is made at its path in the copy, or, when a directory is there already, merged into with no `mkdir`; its
mode and times are set after its contents. A regular file of up to 1 MiB is copied by its descriptors: the source
opened, the copy created as a new file (a file in the way is found by the creation itself, with no lookup before
it), the bytes read and written through one buffer of 64 KB that the copy allocates once for the whole tree, the
mode and both times set on the new descriptor, by one `fsetattrlist(2)` on macOS (by `fchmod` and `futimens` on a
volume that refuses that call, which the walk asks once) and by `fchmod` and `futimens` on the other systems, and both descriptors closed; the
path is not looked up again. A file with a set-id bit is copied by its descriptors at any size, so that the copy
never exists with the bits; any other larger file goes through the system's copy of a file and gets its mode and
times by its path.

## Parameters

| Parameter | Description |
|---|---|
| `from` | the directory to copy; a link to one only with `follow_links` |
| `to` | the path of the copy |
| `o` | what to do with a file in the way and with a link |

## Return value

Nothing, or the [error](error/README.md) of the step that stopped the copy, the operation `copy_dir` and the path the
one it was at: `ENOTDIR` for a `from` that is no directory, `EINVAL` for a `to` inside `from` (a copy that would
never end), `EEXIST` for a file in the way, `ENOTSUP` for a special file, `ELOOP` for a link followed back to a
directory being copied, `ENAMETOOLONG` for a path of the tree past `PATH_MAX` (the first one), a step's own errno
otherwise.

## Complexity

Linear in the number of entries and the bytes of the files; with a clone, linear in the entries alone.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("template/src");
    io::write_file("template/src/main.cpp", "int main() {}\n");
    io::write_file("template/build.sh", "#!/bin/sh\n", io::permissions(0755));
    if (auto r = io::copy_dir("template", "project"); !r) {
        println("{}", r.error().message());
        return 1;
    }
    println("{}", *io::read_text("project/src/main.cpp"));
    println("{:o}", unsigned(io::stat("project/build.sh")->mode & io::permissions::all));
    println("{}", io::copy_dir("template", "template/inner").error().message());
}
```

Output:

```text
int main() {}

755
copy_dir template/inner: Invalid argument
```

## See also

- [copy_dir_options](copy_dir_options.md): a file in the way, a link
- [copy_file](copy_file.md): one file
- [walk_dir](walk_dir.md): a tree entry by entry, for a copy that chooses
- [remove_all](remove_all.md): a tree removed
