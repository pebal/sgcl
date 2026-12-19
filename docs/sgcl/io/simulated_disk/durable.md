[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::durable

```cpp
expected<vector<byte>, error> durable(string_view path) const;
```

Returns what a power loss now keeps of a file at least: its content in the durable state, following
symlinks there. A test asks it after the program's sync, before any crash.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file's path |

## Return value

The bytes, or the error: `ENOENT` when the file's name is not durable, `EISDIR` for a directory.

## Complexity

Linear in the path's elements and the file's size.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk;
    disk.add_file("/f", "old");
    disk.install();
    auto f = io::open("/f", io::open_flags::write);
    f->write("new");
    println("{}", string(disk.durable("/f")->as_slice()));
    f->sync();
    println("{}", string(disk.durable("/f")->as_slice()));
}
```

Output:

```text
old
new
```

## See also

- [sgcl::io::simulated_disk](README.md)
