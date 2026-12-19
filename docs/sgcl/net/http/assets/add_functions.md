[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::add_functions

```cpp
void add_functions(txt::stencil_functions& f) const;
```

Adds the template functions of the files to a table of [stencil_functions](../../../txt/stencil_functions/README.md),
which a program passes to the parse of its templates. Each takes the name piped into it, as the stencil syntax calls
functions in a pipeline:

- `{{ "app.css" | asset }}`: the fingerprinted URL ([url](url.md));
- `{{ "app.js" | integrity }}`: the Subresource Integrity ([integrity](integrity.md));
- `{{ "app.js" | preload | safe_html }}`: the `modulepreload` tags ([preload_links](preload_links.md));
- `{{ "" | importmap }}`: the import map as a value, which a `<script type="importmap">` writes as JSON.

A name the files have not makes the render throw `std::out_of_range`. The functions hold the files: the table keeps
them alive.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the table the functions are added to; a name it has already is replaced |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "console.log('app');\n").value();
    auto files = net::http::assets::load(tree).value();
    txt::stencil_functions f;
    files.add_functions(f);
    txt::html_stencil page(R"(<script type="importmap">{{ "" | importmap }}</script>
<script type="module" src="{{ "app.js" | asset }}"
        integrity="{{ "app.js" | integrity }}"></script>)", f);
    println("{}", page.render({}));
}
```

Output:

```text
<script type="importmap">{"imports":{"/assets/app.js":"/assets/app.23f4382db037.js","app.js":"/assets/app.23f4382db037.js"},"integrity":{"/assets/app.23f4382db037.js":"sha384-rPRZScLflkT7TQZCm+ZlxF6FrkNS3W0IVXfz8H9UIlibING1CsIo2lyawKeYPEQ0"}}</script>
<script type="module" src="/assets/app.23f4382db037.js"
        integrity="sha384-rPRZScLflkT7TQZCm&#43;ZlxF6FrkNS3W0IVXfz8H9UIlibING1CsIo2lyawKeYPEQ0"></script>
```

## See also

- [txt::html_stencil](../../../txt/html_stencil/README.md)
- [assets](README.md)
