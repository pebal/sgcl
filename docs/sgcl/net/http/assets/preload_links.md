[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::preload_links

```cpp
string preload_links(string_view entry) const;
```

Returns the module's [preload](preload.md) list as HTML, one `<link rel="modulepreload" href="…" integrity="…">` tag
for each URL, for the `<head>` of a page; `&` in a URL written `&amp;`. In a template, `{{ "app.js" | preload |
safe_html }}` writes the same ([add_functions](add_functions.md)).

## Parameters

| Parameter | Description |
|---|---|
| `entry` | the module the page loads |

## Return value

The tags, without separators.

## Complexity

Linear in the modules and imports reached.

## Exceptions

`std::out_of_range` for a name the files have not.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "import './util.js';\n").value();
    tree.write_file("util.js", "export {};\n").value();
    auto files = net::http::assets::load(tree).value();
    println("{}", files.preload_links("app.js"));
}
```

Output:

```text
<link rel="modulepreload" href="/assets/util.8e609bb71c20.js" integrity="sha384-z0dQZuTpVhlJhRpzBVjQTCgdq+BUSh89DMD4c8ea5gn4XTF+416jeLVKPWSl2O8q">
```

## See also

- [preload](preload.md)
- [assets](README.md)
