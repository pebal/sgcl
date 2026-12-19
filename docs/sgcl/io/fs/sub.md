[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::sub

```cpp
fs sub(const string& dir) const;
```

Returns the tree under a directory as a file system of its own, Go's `fs.Sub`: its names are under `dir`, and none of
them reaches above it; its errors name its own names. Its links resolve within it: [resolve](resolve.md) walks the
base below `dir` as a root of its own, an absolute target from `dir`, a `..` stopping there. `"."` is this file system itself. A `dir` that is no valid name
gives a file system whose every call fails with [errc::invalid_path](../errc.md), as this one's would. Its
[close](close.md) closes this file system, which every other value of it then sees closed.

## Parameters

| Parameter | Description |
|---|---|
| `dir` | the directory |

## Return value

The file system of the directory.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the value is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.mkdir_all("site/css").value();
    files.write_file("site/index.html", "<h1>").value();
    io::fs site = files.sub("site");
    vector<io::directory_entry> entries = site.read_dir(".").value();
    for (const io::directory_entry& e : entries) {
        println("{}", e.name);
    }
}
```

Output:

```text
css
index.html
```

## See also

- [overlay](../overlay.md)
- [sgcl::io::fs](README.md)
