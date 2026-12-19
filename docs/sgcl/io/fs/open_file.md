[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::open_file

```cpp
expected<fs_file, error> open_file(const string& name, const open_mode& m = {}) const;
```

Opens a file of the tree by handle ([fs_file](../fs_file/README.md)), to be read and written at positions, its
attributes read and set: what a file server does with a file a client opens. [open_mode](../open_mode.md) says how —
for reading by default, for writing, made when absent, exclusively, emptied, appended to. Its last element is never
followed out of the tree. A file system without `open_file` of its own gives its [read_file](read_file.md)'s bytes
behind the handle for reading, and refuses the rest with `EROFS`.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file's name in the tree |
| `m` | how it is opened |

## Return value

The open file, or the [error](../error/README.md): `ENOENT`, `EEXIST` with `create` and `exclusive`, `EISDIR` for a
directory, `EPERM` for what is no regular file, [errc::invalid_path](../errc.md), `ENAMETOOLONG`, `EROFS` for a
change on a read-only tree, on a [memory_fs](../memory_fs.md) `ENOSPC` past `max_nodes`, the system's error of
`open`.

## Complexity

The file system's: one `openat` from the root's descriptor on the disk (macOS: with no link on the way), a lookup in
memory.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    io::fs_file f = tree.open_file("upload.bin", {.write = true, .create = true, .truncate = true}).value();
    f.write_at(string("chunk2").as_span(), 6).value();
    f.write_at(string("chunk1").as_span(), 0).value();
    f.close().value();
    println("{}", tree.read_text("upload.bin").value());
    println("{}", tree.open_file(".").error().message());
}
```

Output:

```text
chunk1chunk2
open_file .: Is a directory
```

## See also

- [fs_file](../fs_file/README.md), [open_mode](../open_mode.md)
- [open](open.md): a file as a reader from its start
- [sgcl::io::fs](README.md)
