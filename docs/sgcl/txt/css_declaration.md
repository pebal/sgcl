[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_declaration

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_declaration {
        string name;
        string value;
        bool important = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

A declaration of a rule's block: `margin: 0 !important`.

## Member objects

| Field | Description |
|---|---|
| `name` | its name as written (`margin`, `--x`) |
| `value` | its value's text, white space at its ends and `!important` taken off |
| `important` | `!important` (any case, white space and comments between) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto d = txt::css_stylesheet::parse("a { margin : 0 auto ! IMPORTANT }").rules()[0].declarations[0];
    println("[{}] [{}] {}", d.name, d.value, d.important);
    return 0;
}
```

Output:

```text
[margin] [0 auto] true
```

## See also

- [css_rule](css_rule.md)
