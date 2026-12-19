[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::read_text

```cpp
expected<string, error> read_text(string_view name) const;
```

Returns a whole file as a string, its bytes as they are.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file |

## Return value

The text, or the error of [read_file](read_file.md), its operation `read_file`.

## Complexity

Linear in the file's size.

## Exceptions

As [read_file](read_file.md).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.write_file("note", "hi").value();
    println("{}", files.read_text("note").value());
}
```

Output:

```text
hi
```

## See also

- [read_file](read_file.md)
- [sgcl::io::fs](README.md)
