[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::mkdir_all

```cpp
expected<void, error> mkdir_all(string_view name) const;
```

Makes a directory and its missing parents; a directory there already is no error. Made of [stat](stat.md) and
[mkdir](mkdir.md), so any file system with those has it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the directory; "." does nothing |

## Return value

Nothing, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `ENOTDIR` for a file on the way, the error of a
mkdir.

## Complexity

Linear in the elements of the name.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.mkdir_all("a/b/c").value();
    println("{}", files.stat("a/b/c").value().is_directory());
}
```

Output:

```text
true
```

## See also

- [mkdir](mkdir.md)
- [sgcl::io::fs](README.md)
