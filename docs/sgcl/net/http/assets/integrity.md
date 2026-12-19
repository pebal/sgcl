[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::integrity

```cpp
string integrity(string_view name) const;
```

Returns the Subresource Integrity of a file by its name: `sha384-` and the base64 of its SHA-384, for the `integrity`
attribute of a `<script>` or `<link>` tag, with which a browser refuses a file whose bytes are not these.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file's name in the tree |

## Return value

The integrity.

## Complexity

Logarithmic in the files.

## Exceptions

`std::out_of_range` for a name the files have not.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "alert(1)").value();
    auto files = net::http::assets::load(tree).value();
    println("{}", files.integrity("app.js"));
}
```

Output:

```text
sha384-HT2E9NfWiuQ/w1PRai+hTyqW16NIoCGA/m8VQDUopfAtcz6YQjtsMmQd5uRbVDpW
```

## See also

- [url](url.md)
- [assets](README.md)
