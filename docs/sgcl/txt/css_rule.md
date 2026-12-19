[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_rule

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_rule {
        static constexpr size_t npos = size_t(-1);

        css_rule_kind kind = css_rule_kind::style;
        string name;
        string prelude;
        vector<css_declaration> declarations;
        string block;
        bool has_block = false;
        size_t parent = npos;
        size_t descendants = 0;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

A rule of a [css_stylesheet](css_stylesheet/README.md): a style rule, or an at-rule. Its `npos` is the parent of a
rule at the top.

## Member objects

| Field | Description |
|---|---|
| `kind` | a style rule or an at-rule ([css_rule_kind](css_rule_kind.md)) |
| `name` | an at-rule's name, without its `@` (`media`); empty for a style rule |
| `prelude` | a style rule's selector list, an at-rule's prelude: their text, white space at the ends taken off |
| `declarations` | the declarations of its block, in order ([css_declaration](css_declaration.md)) |
| `block` | an at-rule of no grammar known here: its block's text; empty otherwise |
| `has_block` | false for an at-rule a `;` ends (`@import`) |
| `parent` | the index in [rules](css_stylesheet/rules.md) of the rule it is nested in; `npos` at the top |
| `descendants` | the rules nested in it at any depth, which follow it |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto r = txt::css_stylesheet::parse("@layer base;").rules()[0];
    println("{} {} {}", r.name, r.prelude, r.has_block);
    return 0;
}
```

Output:

```text
layer base false
```

## See also

- [css_stylesheet](css_stylesheet/README.md)
