[sgcl](../../README.md) › [txt](../README.md) › [html_stencil_set](README.md)

# sgcl::txt::html_stencil_set::names

```cpp
vector<string> names() const;
```

The names [render](render.md) takes: the files and the defines of the files whose name begins with `_`, sorted.

## Parameters

None.

## Return value

The names.

## Complexity

Linear in the names.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("page", "x");
    files.insert_or_assign("_parts", "{{ define \"nav\" }}n{{ end }}");
    for (const auto& n : txt::html_stencil_set::parse(files).value().names()) {
        println("{}", n);
    }
    return 0;
}
```

Output:

```text
_parts
nav
page
```

## See also

- [contains](contains.md)
- [html_stencil_set](README.md)
