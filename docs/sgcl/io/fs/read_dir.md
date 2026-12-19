[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::read_dir

```cpp
expected<vector<directory_entry>, error> read_dir(string_view name) const;
```

Returns the entries of a directory, sorted by name ([directory_entry](../directory_entry/README.md)): each one's name,
its path in this tree (`docs/a.txt`), its type.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the directory, "." for the root |

## Return value

The entries, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `ENOENT`, `ENOTDIR`.

## Complexity

Linear in the entries.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.mkdir_all("docs/img").value();
    files.write_file("docs/b.txt", "b").value();
    files.write_file("docs/a.txt", "a").value();
    vector<io::directory_entry> entries = files.read_dir("docs").value();
    for (const io::directory_entry& e : entries) {
        println("{} {}", e.path, e.is_directory());
    }
}
```

Output:

```text
docs/a.txt false
docs/b.txt false
docs/img true
```

## See also

- [stat](stat.md)
- [sgcl::io::fs](README.md)
