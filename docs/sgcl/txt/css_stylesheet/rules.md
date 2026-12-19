[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::css_stylesheet::rules

```cpp
slice<const css_rule> rules() const noexcept;
```

Every rule of the sheet in document order, a rule before those nested in it: the `descendants` rules after a rule
are inside it, and its own children are those whose `parent` is its index ([css_rule](../css_rule.md)).

## Parameters

None.

## Return value

The rules, a [slice](../../core/slice/README.md) of the buffer they lie in, nothing copied: they live as long as any
slice of them, after the sheet and every copy of it are gone.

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
    auto sheet = txt::css_stylesheet::parse("@media x { a { b: c } d { e: f } } g { h: i }");
    auto rules = sheet.rules();
    for (size_t k = 0; k < rules.size(); ++k) {
        if (rules[k].parent == txt::css_rule::npos) {
            println("{} top {}", k, rules[k].descendants);
        } else {
            println("{} in {} {}", k, rules[k].parent, rules[k].descendants);
        }
    }
    return 0;
}
```

Output:

```text
0 top 2
1 in 0 0
2 in 0 0
3 top 0
```

## See also

- [css_rule](../css_rule.md)
- [css_stylesheet](README.md)
