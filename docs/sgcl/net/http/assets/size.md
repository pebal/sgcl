[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::size

```cpp
size_t size() const noexcept;
```

Returns how many files the assets hold: the files of the tree the pattern took, or the manifest's entries.

## Parameters

None.

## Return value

The count; 0 for an assets of no files.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir_all("img").value();
    tree.write_file("img/a.png", "a").value();
    tree.write_file("img/b.png", "b").value();
    tree.write_file("app.js", "").value();
    println("{}", net::http::assets::load(tree).value().size());
}
```

Output:

```text
3
```

## See also

- [assets](README.md)
