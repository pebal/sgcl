[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::stream_size

```cpp
expected<uint64_t, error> stream_size() const;
```

The size of the file in bytes, from the tree's [stat](stat.md) of the open file: the name the family
[reader_at](../family/reader_at.md) asks for, so that a file read at positions knows its size. Nothing is moved: an
`fs_file` has no position.

## Parameters

None.

## Return value

The size, or the [error](../error/README.md) of the tree's stat: `EBADF` for a closed file.

## Complexity

That of the tree's stat: one system call under a [dir_fs](../dir_fs.md), a lookup in a
[memory_fs](../memory_fs.md).

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("notes.txt", "ten bytes!").value();
    io::fs_file f = tree.open_file("notes.txt").value();
    println("{}", *f.stream_size());
    if (auto done = f.close(); !done) println("{}", done.error().message());
    println("{}", f.stream_size().error().message());
}
```

Output:

```text
10
stat notes.txt: Bad file descriptor
```

## See also

- [stat](stat.md): the open file's attributes
- [read_at](read_at.md): a read at a position, which the size bounds
- [sgcl::io::fs_file](README.md)
