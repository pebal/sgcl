[sgcl](../../README.md) › [txt](../README.md) › [css_stylesheet](README.md)

# sgcl::txt::css_stylesheet::parse

```cpp
static css_stylesheet parse(string_view text, const css_parse_options& options = {});
```

Reads a stylesheet as CSS Syntax Level 3's "parse a stylesheet" reads it, with the nesting of style rules of CSS
Nesting; never fails. What the standard recovers from is recovered and listed ([errors](errors.md)): a declaration
with no colon is dropped to its `;`, a block the end of the text closes is closed, a rule whose prelude reaches the end
of the text is dropped. Past `max_tokens` the rest of the text is not read, and a block deeper than `max_depth` is
kept as its text ([css_parse_options](../css_parse_options.md)), each with an error saying so.

## How it works

As [css_stylesheet](README.md) says: one tokenizing, one walk with a stack of the blocks open.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the CSS |
| `options` | the most tokens, the deepest block |

## Return value

The sheet.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto sheet = txt::css_stylesheet::parse("a { color red; margin: 0 } b {");
    println("{} rules, {} errors", sheet.rules().size(), sheet.errors().size());
    println("{}: {}", sheet.rules()[0].declarations[0].name, sheet.rules()[0].declarations[0].value);
    return 0;
}
```

Output:

```text
2 rules, 2 errors
margin: 0
```

## See also

- [errors](errors.md)
- [css_stylesheet](README.md)
