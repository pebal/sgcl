[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::operator== (sgcl::txt::css_stylesheet)

```cpp
friend bool operator==(const css_stylesheet& a, const css_stylesheet& b) noexcept;
```

Whether two handles share one parsed sheet: a copy and the sheet it was copied from are equal, two sheets parsed from
the same text are not. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the sheets compared |

## Return value

`true` when the two hold the same parsed sheet.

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
    auto a = txt::css_stylesheet::parse("p { color: red }");
    auto b = a;
    auto c = txt::css_stylesheet::parse("p { color: red }");
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [parse](parse.md): reads a sheet
- [sgcl::txt::css_stylesheet](README.md)
