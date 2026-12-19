[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::css_stylesheet::css_stylesheet

```cpp
css_stylesheet() noexcept;
```

An empty sheet: no rules, no errors.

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
    txt::css_stylesheet sheet;
    println("{} [{}]", sheet.size(), sheet.to_string());
    return 0;
}
```

Output:

```text
0 []
```

## See also

- [parse](parse.md)
- [css_stylesheet](README.md)
