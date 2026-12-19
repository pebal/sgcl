[sgcl](../../README.md) › [txt](../README.md) › [html_stencil_set](README.md)

# sgcl::txt::html_stencil_set::html_stencil_set

```cpp
html_stencil_set() noexcept;
```

An empty set: it holds no template, [contains](contains.md) answers false and [render](render.md) answers that
there is no template of the name.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil_set set;
    println("{} {}", set.names().size(), set.render("page", txt::value()).error().message());
    return 0;
}
```

Output:

```text
0 no template of that name in the set
```

## See also

- [parse](parse.md)
- [html_stencil_set](README.md)
