[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_rule_kind

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class css_rule_kind : uint8_t { style, at };
}
```

What a [css_rule](css_rule.md) is.

| Value | Description |
|---|---|
| `style` | a selector list and a block of declarations, and the rules nested in it |
| `at` | an at-rule: `@media`, `@import`, `@font-face` … |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto r = txt::css_stylesheet::parse("@media x {} a {}").rules();
    println("{} {}", r[0].kind == txt::css_rule_kind::at, r[1].kind == txt::css_rule_kind::style);
    return 0;
}
```

Output:

```text
true true
```

## See also

- [css_rule](css_rule.md)
