[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_tokens

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    expected<vector<css_token>, css_token_error> css_tokens(string_view text,
                                                            size_t max_tokens = size_t(1) << 22);
}
```

The tokens of a text as the tokenizer of CSS Syntax Level 3 (4) reads them after the text's preprocessing (3.3: CR
LF, CR and FF a line feed, NUL and an invalid byte U+FFFD): identifiers, functions, at-keywords, hashes, strings and
bad strings, URLs and bad URLs, numbers, percentages and dimensions with their values, white space, the punctuation,
CDO and CDC, and delimiters ([css_token_kind](css_token_kind.md)). Comments are tokens of their own, where the
standard drops them: a minifier and a highlighter need them. The tokens follow one another and cover the whole text;
each is where it is in the text (two offsets, nothing copied).

## How it works

One pass over the bytes, each token consumed by the standard's algorithm for its first code point: no copy of the
text, no allocation but the vector of tokens (32 bytes a token). A number's value is read from its own characters.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the CSS |
| `max_tokens` | the most tokens |

## Return value

The tokens, or a [css_token_error](css_token_error/README.md): more than `max_tokens` tokens, with the byte where
the reading stopped, or a text of 4 GiB or more, with 0.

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
    string css = "a:hover{margin:-.5em 10%}";
    auto t = txt::css_tokens(css).value();
    for (const auto& token : t) {
        print("[{}]", css.as_string_view().substr(token.begin, token.end - token.begin));
    }
    println("");
    println("{} {}", t[6].kind == txt::css_token_kind::dimension, t[6].number);
    return 0;
}
```

Output:

```text
[a][:][hover][{][margin][:][-.5em][ ][10%][}]
true -0.5
```

## See also

- [css_token](css_token.md), [css_token_kind](css_token_kind.md)
- [css_token_error](css_token_error/README.md): why a text gave no tokens
- [css_stylesheet](css_stylesheet/README.md): the rules the tokens make
