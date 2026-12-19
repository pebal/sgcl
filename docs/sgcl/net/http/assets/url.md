[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::url

```cpp
string url(string_view name) const;
```

Returns the fingerprinted URL of a file by its name in the tree: the prefix, then the name with the first 12 hex
characters of its SHA-256 before its last extension, percent-encoded as a browser keeps a URL's path: `app.js` →
`/assets/app.3f9a1c0b7e21.js`. What a page links a stylesheet, an image or a script with.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file's name in the tree, `lib/x.js` |

## Return value

The URL.

## Complexity

Logarithmic in the files: a binary search.

## Exceptions

`std::out_of_range` for a name the files have not.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("my photo.png", "not really a png").value();
    tree.write_file("LICENSE", "Apache-2.0\n").value();
    auto files = net::http::assets::load(tree).value();
    println("{}", files.url("my photo.png"));
    println("{}", files.url("LICENSE"));
}
```

Output:

```text
/assets/my%20photo.e90137d39de3.png
/assets/LICENSE.31d33b6815f8
```

## See also

- [integrity](integrity.md)
- [assets](README.md)
