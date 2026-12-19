[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::stencil_error

```cpp
#include <sgcl/txt/stencil.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class stencil_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

Where a source stopped being a template, and why, for whoever has to fix it: what [parse](../stencil/parse.md) answers
when a source is not a template, and what the `bad_expected_access<stencil_error>` of a
[constructor](../stencil/stencil.md) carries. A byte offset alone is no use to a person looking at a file, so the line
and the column come with it, both counted from one. Go's `template.Parse` answers an `error` whose text holds the
name of the template and the line; here the parts are apart. A render within [stencil_options](../stencil_options.md)
that reaches one of its limits answers one too, its offset 0 and its line and column 1, the limit being the whole
render's and not a place in the source. An error of a [stencil_set](../stencil_set/README.md)'s parse names the file
it is in ([file](file.md)).

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- Three numbers, a pointer to a reason the library keeps for the whole run of the program, and the name of a file of
  a set (a string of the library, shared by copies): it is copied freely.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](stencil_error.md) | makes the error |
| [offset](offset.md) | the byte the reading stopped on |
| [line](line.md) | its line, from 1 |
| [column](column.md) | its column, from 1 |
| [message](message.md) | why, in a few words |
| [file](file.md) | the file of a set the place is in |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::stencil::parse("Hello, {{ name ");
    if (!t) {
        println("{}:{}: {}", t.error().line(), t.error().column(), t.error().message());
    }
    return 0;
}
```

Output:

```text
1:8: the action is not closed
```

## See also

- [parse](../stencil/parse.md): what answers one
- [render](../stencil/render.md) within [stencil_options](../stencil_options.md): what answers one too
- [stencil](../stencil/README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
