[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_token

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_token {
        css_token_kind kind = css_token_kind::delim;
        uint32_t begin = 0;
        uint32_t end = 0;
        double number = 0;
        bool integer = false;
        bool id = false;
    };
}
```

A token of CSS Syntax Level 3 ([css_tokens](css_tokens.md)): its kind and where it is in the text.

## Member objects

| Field | Description |
|---|---|
| `kind` | what it is ([css_token_kind](css_token_kind.md)) |
| `begin`, `end` | its bytes in the text, `[begin, end)` |
| `number` | a number's, a percentage's or a dimension's value (4.3.12), read whatever the C locale; past a double's range the infinity or the zero the digits say |
| `integer` | the type flag: the number has no `.` and no exponent |
| `id` | a hash's type flag: what follows its `#` would start an identifier (an id selector) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::css_tokens("1e3px #a1 #1a").value();
    println("{} {} {} {}", t[0].number, t[0].integer, t[2].id, t[4].id);
    return 0;
}
```

Output:

```text
1000 false true false
```

## See also

- [css_tokens](css_tokens.md)
