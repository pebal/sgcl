[sgcl](../../README.md) › [txt](../README.md) › [html_stencil_set](README.md)

# sgcl::txt::html_stencil_set::contains

```cpp
bool contains(string_view name) const noexcept;
```

Whether `name` is a file of the set or a define of a file whose name begins with `_` (a shared partial): what
[render](render.md) takes.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name |

## Return value

Whether the set holds it.

## Complexity

Logarithmic in the names.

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
    files.insert_or_assign("_parts", "{{ define \"nav\" }}n{{ end }}{{ define \"foot\" }}f{{ end }}");
    auto set = txt::html_stencil_set::parse(files).value();
    println("{} {} {}", set.contains("page"), set.contains("nav"), set.contains("other"));
    return 0;
}
```

Output:

```text
true true false
```

## See also

- [names](names.md)
- [html_stencil_set](README.md)
