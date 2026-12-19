[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::resolve

```cpp
expected<string, error> resolve(string_view path, bool follow_last = true) const;
```

Returns the name a path reaches in the tree, as a server's `REALPATH` answers it: the path as a client writes it — `/`
or empty for the root, `.` and `..` allowed — walked from the root with every symbolic link on its way followed within
the tree, and the last element's too when `follow_last`. The tree is a chroot: a `..` stops at the root, an absolute
link target is taken from the tree's root, a relative one from the link's directory, at most 40 links. The result is a
valid name (`.` for the root); a last element that is not there is named, a name to make. A file system without links
gives the path cleaned and its last element's directory looked at.

## How it works

One walk of the tree, linear in the path's length. On a [dir_fs](../dir_fs.md) the walk is by descriptors from the
root's: on macOS a path with no `.` or `..` and no link on its way is answered by one `fstatat` (the common case);
otherwise one `fstatat` for each run of directories between links and `..`, about ten to find a link in a run, an
`open` every 32 levels and one before each link's read; elsewhere an `fstatat` and an `openat` a level. On a
[memory_fs](../memory_fs.md) a lookup a component; below [sub](sub.md) and [overlay](../overlay.md) the base's walk
(both trees at once for an overlay, a component the upper's where it has it); a [mapped_fs](../mapped_fs.md) maps the
path once and walks the base below the root the hook mapped it under. A file system of the program's with links is
walked by names, an `lstat` and a `read_link` of each prefix, the prefix joined in one buffer of the walk and given
to them as a view, at most 256 KiB of names joined in a walk.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path as a client gives it: absolute or relative to the root, with `.` and `..` |
| `follow_last` | whether a link at the end is followed; `false`: the link itself is named, as `lstat` takes it |

## Return value

The name, or the [error](../error/README.md): `ENOENT` for a directory on the way that is not there, `ENOTDIR`;
`ELOOP` past 40 links, or past as many components walked in all as a name may have (1024 on macOS, 4096 on Linux:
`..` and links' targets counted); `ENAMETOOLONG` for a path longer than a name may be (1023 bytes on macOS, 4095 on
Linux) or that links lengthen past it, or with an element over 255 bytes (refused before any look), or past 256 KiB
of joined names on a file system of the program's; `EINVAL` for a NUL.

## Complexity

Linear in the length of the path and of the links' targets met.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir_all("www/v2").value();
    tree.symlink("/www/v2", "current").value();
    tree.symlink("../../..", "www/v2/up").value();

    println("{}", tree.resolve("current/index.html").value());
    println("{}", tree.resolve("/www/../current").value());
    println("{}", tree.resolve("www/v2/up/etc").value());  // a chroot: ".." stops at the root
    println("{}", tree.resolve("current", false).value());
}
```

Output:

```text
www/v2/index.html
www/v2
etc
current
```

## See also

- [lstat](lstat.md), [read_link](read_link.md), [symlink](symlink.md)
- [mapped_fs](../mapped_fs.md): resolve under a per-user mapping
- [sgcl::io::fs](README.md)
