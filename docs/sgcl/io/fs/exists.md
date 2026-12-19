[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::exists

```cpp
bool exists(string_view name) const;
```

Checks whether something is at a name: whether [stat](stat.md) of it succeeds.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name in the tree |

## Return value

`true` when the name is there; `false` for an invalid name too.

## Complexity

As [stat](stat.md).

## Exceptions

As [stat](stat.md).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.mkdir("d").value();
    println("{} {} {}", files.exists("d"), files.exists("e"), files.exists("../d"));
}
```

Output:

```text
true false false
```

## See also

- [stat](stat.md)
- [sgcl::io::fs](README.md)
