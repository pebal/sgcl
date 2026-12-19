[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::read_link

```cpp
expected<string, error> read_link(string_view name) const;
```

Returns a symbolic link's target as it is stored, unresolved: an absolute target names the tree's root, never the
disk's. [resolve](resolve.md) is what follows it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the link's name in the tree |

## Return value

The target, or the [error](../error/README.md): `EINVAL` for a name that is no link (and on a file system without
links), [errc::invalid_path](../errc.md), `ENAMETOOLONG`, `ENOENT`.

## Complexity

Linear in the target's length.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir("www").value();
    tree.symlink("/www", "site").value();
    println("{}", tree.read_link("site").value());
    println("{}", tree.read_link("www").error().message());
}
```

Output:

```text
/www
read_link www: Invalid argument
```

## See also

- [symlink](symlink.md), [resolve](resolve.md)
- [sgcl::io::fs](README.md)
