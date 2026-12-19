[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::operator== (sgcl::txt::css_selector)

```cpp
friend bool operator==(const css_selector& a, const css_selector& b) noexcept;
```

Whether two handles share one read selector: a copy and the selector it was copied from are equal, two selectors
read from the same text are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the selectors compared |

## Return value

`true` when the two hold the same read selector, or both none.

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
    txt::css_selector a("ul > li");
    txt::css_selector b = a;
    txt::css_selector c("ul > li");
    println("{} {} {}", a == b, a == c, txt::css_selector() == txt::css_selector());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](css_selector.md): reads a selector
- [sgcl::txt::css_selector](README.md)
