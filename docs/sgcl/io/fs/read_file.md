[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::read_file

```cpp
expected<vector<byte>, error> read_file(string_view name) const;
```

Returns a whole file as bytes.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file |

## Return value

The bytes, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `ENOENT`, `EISDIR`.

## Complexity

Linear in the file's size.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    vector<byte> data = {byte{1}, byte{2}, byte{3}};
    files.write_file("blob", data).value();
    println("{}", files.read_file("blob").value());
}
```

Output:

```text
[1, 2, 3]
```

## See also

- [read_text](read_text.md)
- [open](open.md)
- [sgcl::io::fs](README.md)
