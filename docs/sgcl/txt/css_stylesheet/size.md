[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::css_stylesheet::size

```cpp
size_t size() const noexcept;
```

The rules at the top level of the sheet: those whose `parent` is `css_rule::npos`.

## Parameters

None.

## Return value

Their number.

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
    auto sheet = txt::css_stylesheet::parse("a, b > c { color: red; margin: 0 !important }\n"
                                            "@media print { a { x: y } } @import 'q.css';");
    println("{} at the top, {} in all", sheet.size(), sheet.rules().size());
    return 0;
}
```

Output:

```text
3 at the top, 4 in all
```

## See also

- [rules](rules.md)
- [css_stylesheet](README.md)
