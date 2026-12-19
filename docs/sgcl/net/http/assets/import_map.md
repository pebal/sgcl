[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::import_map

```cpp
string import_map() const;
```

Returns the import map of the files as JSON, for a `<script type="importmap">` before the page's first module: under
`imports`, each module, JSON, CSS and WebAssembly file by its logical URL (`/assets/lib/x.js`, so that a relative
import resolves to it) and by its name (`lib/x.js`, a bare specifier) to its fingerprinted URL; under `integrity`, the
integrity of each fingerprinted URL (WHATWG HTML §8.1.5), which the browser checks the modules it imports with. No
`scopes`: one version of each file. Made once with the files.

## Parameters

None.

## Return value

The JSON text; `{"imports":{}}` for an assets of no files.

## Complexity

Linear in the map: a copy of its text.

## Exceptions

None.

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
    println("{}", files.import_map());
}
```

Output:

```text
{"imports":{"/assets/app.js":"/assets/app.8a8988eb1169.js","app.js":"/assets/app.8a8988eb1169.js","/assets/util.js":"/assets/util.8e609bb71c20.js","util.js":"/assets/util.8e609bb71c20.js"},"integrity":{"/assets/app.8a8988eb1169.js":"sha384-2bEXi13XYpXoIyx1HW4toy2bl3Bjhz5uaRKa4K4EcOO3Yodaq/cFsA7fIaZSsrau","/assets/util.8e609bb71c20.js":"sha384-z0dQZuTpVhlJhRpzBVjQTCgdq+BUSh89DMD4c8ea5gn4XTF+416jeLVKPWSl2O8q"}}
```

## See also

- [add_functions](add_functions.md): `{{ "" | importmap }}` in a template
- [assets](README.md)
