[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::mkdir

```cpp
expected<void, error> mkdir(string_view name, permissions p = permissions(0755)) const;
```

Makes one directory with the permissions `p`: on the disk the process's umask applies to them, as `mkdir(2)` does;
a [memory_fs](../memory_fs.md) keeps them as given; a file system without modes ignores them. A file system of the
program's whose `mkdir` takes only a name is called with the name.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the directory; never the root |
| `p` | its [permissions](../permissions.md), `0755` by default |

## Return value

Nothing, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `EEXIST`, `ENOENT` for a parent that is not there,
`EROFS`.

## Complexity

The file system's.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    println("{} {}", bool(files.mkdir("d")), files.mkdir("d").error().is_exists());
    files.mkdir("private", io::permissions(0700)).value();
    println("{:o}", unsigned(files.stat("private").value().mode));
}
```

Output:

```text
true true
700
```

## See also

- [mkdir_all](mkdir_all.md)
- [sgcl::io::fs](README.md)
