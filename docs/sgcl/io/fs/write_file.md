[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::write_file

```cpp
expected<void, error> write_file(string_view name, const slice<const byte>& data) const;    // (1)
expected<void, error> write_file(string_view name, const string& text) const;               // (2)
template<class T>
expected<void, error> write_file(string_view name, const T& text) const;                    // (3)
```

Writes a whole file, made or replaced.

1. Bytes.
2. The characters of a string.
3. A text slice, a literal, a character array, a `std::string_view` or a `std::string`, its bytes as (1) writes
   them: takes part only for these. A text slice is written as it is; any other is copied into a string first, one
   allocation, since (1) holds its bytes with their owner.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file; never the root |
| `data` | the bytes |
| `text` | the text |

## Return value

Nothing, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`) or the root, `ENAMETOOLONG` for one longer than a name may be, `EROFS` for a file system without writes,
`ENOENT` for a parent that is not there, `EISDIR`; on a [dir_fs](../dir_fs.md), [errc::insecure_path](../errc.md) for a
name that would leave the root, a symbolic link as its last element that points outside or nowhere among them.

## Complexity

Linear in the bytes.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.write_file("a", "first").value();
    files.write_file("a", "second").value();
    println("{}", files.read_text("a").value());
    println("{}", files.write_file("missing/a", "x").error().is_not_found());
}
```

Output:

```text
second
true
```

## See also

- [mkdir_all](mkdir_all.md)
- [sgcl::io::fs](README.md)
