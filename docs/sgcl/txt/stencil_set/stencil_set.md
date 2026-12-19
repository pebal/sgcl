[sgcl](../../README.md) › [txt](../README.md) › [stencil_set](README.md)

# sgcl::txt::stencil_set::stencil_set

```cpp
stencil_set() noexcept;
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
    txt::stencil_set set;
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
- [stencil_set](README.md)
