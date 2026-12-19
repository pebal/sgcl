[sgcl](../README.md) › [io](README.md)

# sgcl::io::memory_fs

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    fs memory_fs(const memory_fs_options& o = {}) noexcept;
}
```

Returns an empty tree in memory as a [file system](fs/README.md), every method its own: Go's `fstest.MapFS`, writable.
For a test without a disk, and for what a program makes and serves (a generated report, uploaded files). The copies of
the handle share the tree; any thread may call it (one lock). A read keeps the bytes it read: a write gives the file new
bytes rather than changing the old. So an `open` copies nothing: its reader reads the file's bytes where they lie and
holds them while it lives; `read_file` gives a copy of its own. The tree has symbolic links and hard links, the modes,
owners and times a file server sets, and files opened by handle ([open_file](fs/open_file.md)). Its
[limits](memory_fs_options.md) — the bytes of its files and links' targets, one file's bytes, its entries — are taken
from the managed heap's limit unless given: a tree served to peers cannot grow past them, and a growth past one is
`ENOSPC` (`EFBIG` for one file), never a managed allocation the heap refuses. It holds nothing of the system: its
[close](fs/close.md) does nothing, and the tree goes on working.

## How it works

The tree is a tree of directories, as a disk's is: a directory holds its entries sorted by their names, and a name
given to a call is walked from the root a component after another, each looked up in its directory, without making a
string of a part of the name. A file or a directory costs its node, its entry in its parent and its own name, never
its path, whatever its depth. `mkdir_all` makes the missing directories in one walk of the name; `rename` moves one
entry, with all under it; `remove` takes one entry out. A write makes the file a node of its own bytes; nothing else
is copied. A file opened by handle is its node: a write at a position changes the node's bytes in place, copying them
once first when a reader of `open` still holds them, and grows them by doubling within the limits.

While the tree has no link, a name is walked as it is, where it lies; once a link is made, each call resolves its name
within the tree into one string of the call (a chroot: an absolute target from the root, `..` stopping at it, at most
40 links), and a file server's view of the tree refuses a link on a name's way instead of following it. The limits are counted under the tree's lock on every
growth: a file's bytes and a link's target against `max_bytes`, each entry with its name (at most 255 bytes, about
550 bytes of the managed heap in all) against `max_nodes`.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the tree's [limits](memory_fs_options.md); zeros, the default, derived from the managed heap's limit |

## Return value

The file system.

## Complexity

Constant: the limits computed. A call on a name is linear in the name's length, and a component's lookup logarithmic in its directory's
entries; a listing is linear in the directory's entries.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs mem = io::memory_fs();
    mem.mkdir("conf").value();
    mem.write_file("conf/app.toml", "port = 8080").value();
    println("{}", mem.read_text("conf/app.toml").value());
    println("{}", mem.stat("conf").value().is_directory());
}
```

Output:

```text
port = 8080
true
```

## See also

- [fs](fs/README.md): the file system as a value
- [memory_fs_options](memory_fs_options.md): its limits
- [dir_fs](dir_fs.md), [memory_fs](memory_fs.md), [embedded_fs](embedded_fs.md), [overlay](overlay.md),
  [mapped_fs](mapped_fs.md)
