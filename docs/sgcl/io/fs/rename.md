[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::rename

```cpp
expected<void, error> rename(string_view from, string_view to) const;                  // (1)
expected<void, error> rename(string_view from, string_view to, bool replace) const;    // (2)
```

Moves a name; a directory moves with everything under it.

1. Replaces a file at the new name.
2. Replaces it only when `replace` is true; false: `EEXIST` when the new name is taken — SFTP's `RENAME`, which
   refuses to overwrite, beside OpenSSH's `posix-rename@openssh.com`, which replaces. On a [dir_fs](../dir_fs.md) a
   look at the new name, then `renameat`; under a [memory_fs](../memory_fs.md)'s lock, at once. A file system of the
   program's with only (1) is given a look of its own and then (1).

## Parameters

| Parameter | Description |
|---|---|
| `from` | the name now |
| `to` | the new name |
| `replace` | whether what is at `to` is replaced |

## Return value

Nothing, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`) (either), `ENAMETOOLONG` for one longer than a name may be, `ENOENT`, `EINVAL` for a directory into
itself, (2) `EEXIST` when `replace` is false and `to` is taken, `EROFS`.

## Complexity

The file system's; in memory linear in the names under a directory moved.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.mkdir_all("old/inner").value();
    files.rename("old", "new").value();
    println("{} {}", files.exists("new/inner"), files.exists("old"));
    files.write_file("a.txt", "a").value();
    files.write_file("b.txt", "b").value();
    println("{}", files.rename("a.txt", "b.txt", false).error().is_exists());
}
```

Output:

```text
true false
true
```

## See also

- [remove](remove.md)
- [sgcl::io::fs](README.md)
