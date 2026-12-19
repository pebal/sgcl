[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::preload

```cpp
vector<string> preload(string_view entry) const;
```

Returns the fingerprinted URLs of a module's static imports, transitively: each file once, in the order the browser
reaches them, depth first as written; a cycle ends where it closes, and a dynamic `import()` is not among them. A page
that names them in `modulepreload` links has the browser fetch the whole graph at once rather than one level of it a
round trip. Empty when the options' `module_graph` was off.

## Parameters

| Parameter | Description |
|---|---|
| `entry` | the module the page loads, its name in the tree |

## Return value

The URLs, without the entry's own.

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
    tree.mkdir_all("lib").value();
    tree.write_file("app.js", "import { a } from './lib/a.js'; import('./lib/later.js');").value();
    tree.write_file("lib/a.js", "import { b } from './b.js';\nexport const a = 1;\n").value();
    // a cycle back to a.js, and an import only inside a template literal
    tree.write_file("lib/b.js", "import { a } from './a.js';\n"
                                "export const b = `${'import \"x.js\"'}`;\n").value();
    tree.write_file("lib/later.js", "export {};\n").value();
    auto files = net::http::assets::load(tree).value();
    for (const string& url : files.preload("app.js")) {
        println("{}", url);
    }
}
```

Output:

```text
/assets/lib/a.16222c881749.js
/assets/lib/b.d075b6dde6bd.js
```

## See also

- [preload_links](preload_links.md), [early_hints](early_hints.md): the same as tags and fields
- [assets](README.md)
