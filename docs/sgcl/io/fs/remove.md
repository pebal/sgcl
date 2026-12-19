[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::remove

```cpp
expected<void, error> remove(string_view name) const;
```

Removes a file or an empty directory.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name; never the root |

## Return value

Nothing, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `ENOENT`, `ENOTEMPTY`, `EROFS`.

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
    files.write_file("tmp", "x").value();
    files.remove("tmp").value();
    println("{}", files.exists("tmp"));
}
```

Output:

```text
false
```

## See also

- [rename](rename.md)
- [sgcl::io::fs](README.md)
