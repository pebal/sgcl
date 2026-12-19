[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::css_stylesheet::errors

```cpp
slice<const css_parse_error> errors() const noexcept;
```

What the reading recovered from, in the order met: each with its byte in the text and a sentence
([css_parse_error](../css_parse_error.md)). A sheet a browser reads without complaint has none.

## Parameters

None.

## Return value

The errors.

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
    auto sheet = txt::css_stylesheet::parse("@font-face { color red; b: c }");
    for (const auto& e : sheet.errors()) {
        println("{}: {}", e.offset, e.message);
    }
    return 0;
}
```

Output:

```text
13: an item of a block of declarations that is not a declaration: dropped
```

## See also

- [parse](parse.md)
- [css_stylesheet](README.md)
