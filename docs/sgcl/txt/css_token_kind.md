[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_token_kind

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class css_token_kind : uint8_t {
        ident, function, at_keyword, hash, string, bad_string, url, bad_url, delim, number, percentage, dimension,
        whitespace, cdo, cdc, colon, semicolon, comma, open_square, close_square, open_paren, close_paren,
        open_curly, close_curly, comment,
    };
}
```

The kinds of the tokens of CSS Syntax Level 3 (4), and the comment, which this library keeps
([css_tokens](css_tokens.md)).

| Value | Description |
|---|---|
| `ident` | an identifier: `color`, `--x` |
| `function` | a name and its `(`: `rgb(`, `url(` before a quote |
| `at_keyword` | `@media` |
| `hash` | `#fff`, `#id` |
| `string` | `"text"`, `'text'` (to the end of the text when it does not close) |
| `bad_string` | a string a line feed ends |
| `url` | `url(x.png)` |
| `bad_url` | a `url(` holding white space, a quote or a `(` inside |
| `delim` | any other code point: `>`, `+`, `!` |
| `number` | `12`, `-.5`, `1e3` |
| `percentage` | `50%` |
| `dimension` | `12px`, `1.5em` |
| `whitespace` | a run of white space |
| `cdo` | `<!--` |
| `cdc` | `-->` |
| `colon` | `:` |
| `semicolon` | `;` |
| `comma` | `,` |
| `open_square` | `[` |
| `close_square` | `]` |
| `open_paren` | `(` |
| `close_paren` | `)` |
| `open_curly` | `{` |
| `close_curly` | `}` |
| `comment` | `/* … */` (to the end of the text when it does not close) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::css_tokens("url(a b) 'x").value();
    println("{} {}", t[0].kind == txt::css_token_kind::bad_url, t[2].kind == txt::css_token_kind::string);
    return 0;
}
```

Output:

```text
true true
```

## See also

- [css_token](css_token.md), [css_tokens](css_tokens.md)
