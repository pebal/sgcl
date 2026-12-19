[sgcl](../README.md) › [io](README.md)

# sgcl::io::open_mode

```cpp
#include <sgcl/io/fs_file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct open_mode {
        bool read = true;
        bool write = false;
        bool create = false;
        bool exclusive = false;
        bool truncate = false;
        bool append = false;
        permissions mode = permissions(0666);
    };
}
```

How [fs::open_file](fs/open_file.md) opens a file of a tree: the flags of `open(2)` and of SFTP's `OPEN` as fields. By
default for reading only. A plain struct, filled by designated initializers in the order of its fields:
`tree.open_file(name, {.write = true, .create = true, .truncate = true})`.

## Member objects

| Member | Description |
|---|---|
| `read` | the file read; `true` by default |
| `write` | the file written; `false` by default |
| `create` | the file made when it is not there; `false` by default |
| `exclusive` | with `create`: `EEXIST` when the file is there (`O_EXCL`); `false` by default |
| `truncate` | the file emptied when opened for writing; `false` by default |
| `append` | every write at the end of the file, whatever its offset; `false` by default |
| `mode` | the permissions of a file made, `0666` by default, the process's umask applied on the disk |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    io::open_mode make_new{.write = true, .create = true, .exclusive = true, .mode = io::permissions(0600)};
    println("{}", bool(tree.open_file("a.txt", make_new)));
    println("{}", tree.open_file("a.txt", make_new).error().is_exists());
    println("{}", tree.open_file("b.txt").error().is_not_found());
}
```

Output:

```text
true
true
true
```

## See also

- [fs::open_file](fs/open_file.md), [fs_file](fs_file/README.md)
- [open_flags](open_flags.md): the flags of a file of the disk by its path
