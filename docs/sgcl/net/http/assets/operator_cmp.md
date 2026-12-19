[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::assets)

```cpp
friend bool operator==(const assets& a, const assets& b) noexcept;
```

Checks whether `a` and `b` are handles of the same files: copies of one handle, not two loaded apart, even of one tree. Two that hold no files (default-constructed) are equal. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one set of files, or both hold none; `false` otherwise.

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
    tree.write_file("site.css", "body { margin: 0; }\n").value();
    auto files = net::http::assets::load(tree).value();
    net::http::assets copy = files;
    auto again = net::http::assets::load(tree).value();
    println("{} {} {}", files == copy, files == again, files != again);
    println("{}", net::http::assets() == net::http::assets());
}
```

Output:

```text
true false true
true
```

## See also

- [(constructor)](assets.md)
- [sgcl::net::http::assets](README.md)
