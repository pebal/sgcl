[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::add_file

```cpp
expected<void, error> add_file(string_view path, span<const byte> data,    // (1)
                               permissions p = permissions(0644));
expected<void, error> add_file(string_view path, string_view text,         // (2)
                               permissions p = permissions(0644));
```

Puts a file on the disk, outside the program's view: its directories made, its content durable at once (a
crash keeps it), a file there before replaced.
1. The bytes, from any contiguous memory: an array on the stack, a `std::vector<byte>`, a `vector<byte>`, a slice.
2. The text: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its
   NUL, as a [string_view](../../core/aliases.md) takes it.

- (1–2) The content is copied into the disk's file: nothing of the arguments is kept past the call.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file's path |
| `data`, `text` | its content |
| `p` | its mode |

## Return value

Nothing, or the error: `EEXIST` when a directory or a link is at the path, `ENOTDIR` when a file is where a directory must be.

## Complexity

Linear in the path's elements and the content.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk;
    disk.add_file("/etc/app/config.toml", "port = 80");
    disk.crash(io::crash_kind::power);
    disk.install();
    println("{}", *io::read_text("/etc/app/config.toml"));
}
```

Output:

```text
port = 80
```

## See also

- [sgcl::io::simulated_disk](README.md)
