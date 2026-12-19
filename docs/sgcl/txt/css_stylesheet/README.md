[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::css_stylesheet

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class css_stylesheet;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

A stylesheet as CSS Syntax Level 3's "parse a stylesheet" reads it: style rules (a selector list and a block of
declarations, and the rules CSS Nesting puts inside one) and at-rules, each by its grammar — `@media`, `@supports`,
`@layer`, `@container`, `@scope` and `@document` hold rules; `@font-face`, `@page`, `@property`, `@counter-style`,
`@font-palette-values` and `@viewport` declarations; `@keyframes` its keyframes; `@import`, `@charset`, `@namespace`
and `@layer`'s statement no block; any other at-rule's block is kept as its text. It never fails: what the standard
recovers from (a declaration with no colon, a block the end closes) is recovered and listed with its place. Go has no
CSS in its standard library.

## Rules

- A handle of one word to the parsed sheet, immutable once parsed: a copy shares it ([operator==](operator_cmp.md)
  says whether two are one), and any number of threads read one.
- A `css_stylesheet` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::css_stylesheet>` and `atomic_ref<txt::css_stylesheet>`, compared by identity.
- The rules are kept in document order, a rule before the rules nested in it ([css_rule](../css_rule.md): its
  `parent` and how many `descendants` follow it).

## How it works

The text is tokenized once ([css_tokens](../css_tokens.md)); the reading walks the tokens with a stack of the blocks
open (no recursion), each block read by the grammar of the rule that opened it. A block nested deeper than
`max_depth` ([css_parse_options](../css_parse_options.md)) is kept as its text. Each block is read once: a
declaration whose value meets a `{` at its top level is a nested rule there (`a:hover { … }`), as CSS Syntax's
current text reads it, so no block is read twice. The memory is the tokens (24 bytes each, while it reads) and the
rules' own strings: the preludes, the declarations' names and values (copies of their text). The rules lie in one
buffer, which the sheet and every slice [rules](rules.md) gave share: they are not destroyed with the sheet, they go
with the buffer, which the collector frees when nothing holds it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](css_stylesheet.md) | an empty sheet |
| [parse](parse.md) | reads a sheet |
| [size](size.md) | the rules at the top level |
| [rules](rules.md) | every rule, in document order |
| [errors](errors.md) | what the reading recovered from |
| [to_string](to_string.md) | the sheet written out |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one parsed sheet |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto sheet = txt::css_stylesheet::parse("a, b > c { color: red; margin: 0 !important }\n"
                                            "@media print { a { x: y } } @import 'q.css';");
    for (const auto& r : sheet.rules()) {
        println("{} [{}] {} declarations", r.kind == txt::css_rule_kind::at ? "@" + r.name : string("style"),
                r.prelude, r.declarations.size());
    }
    return 0;
}
```

Output:

```text
style [a, b > c] 2 declarations
@media [print] 0 declarations
style [a] 1 declarations
@import ['q.css'] 0 declarations
```

## See also

- [css_rule](../css_rule.md), [css_declaration](../css_declaration.md), [css_parse_error](../css_parse_error.md)
- [minify_css](../minify_css.md), [inline_css](../inline_css.md)
- [css_selector](../css_selector/README.md): a rule's selectors, matched
