[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_parse_error

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_parse_error {
        size_t offset = 0;
        const char* message = "";
    };
}
```

A fault a [css_stylesheet](css_stylesheet/README.md)'s reading recovered from: where and why.

## Member objects

| Field | Description |
|---|---|
| `offset` | the byte of the text |
| `message` | why, a sentence of the library's own, of static storage (a pointer to it: a fault is 16 bytes) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto e = txt::css_stylesheet::parse("a { b: c").errors()[0];
    println("{}: {}", e.offset, e.message);
    return 0;
}
```

Output:

```text
8: a block not closed at the end of the sheet
```

## See also

- [css_stylesheet::errors](css_stylesheet/errors.md)
