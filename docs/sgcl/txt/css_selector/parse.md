[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::parse

```cpp
static expected<css_selector, selector_error> parse(const string& text) noexcept;
```

Reads a selector list from a text from outside the program: a setting, a scraper's rules, the user. The grammar is that of Selectors Level 3 and the Level 4 pseudo-classes the [class's page](README.md) lists, with CSS's identifiers, quoted strings, escapes (`#\\31 23`) and comments.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the selector |

## Return value

The selector, or a [selector_error](../selector_error/README.md) with a sentence and the byte of the text where it went wrong: a pseudo-element, a namespace, a pseudo-class this does not know, an unclosed bracket or string, a combinator with nothing after it, a `:has` inside a `:has` (Level 4 does not allow it, through `:not` or `nth-child(… of S)` either; inside `:is` or `:where` it is dropped, as they drop what they cannot read), selectors nested more than 32 deep, more than 256 compounds chained (the chain of a selector nested in a compound counted with that compound and the compounds to its right, matched before it; at byte 0), which bound how deep matching recurses (on a thread whose stack is too small for it, the match throws: [the stack](README.md#rules)).

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto doc = txt::html_document::parse(
        "<ul id=menu><li class=item><a href=/a>A</a></li><li class=\"item new\"><a>B</a></li>"
        "<li class=item><a href=/c lang=pl>C</a></li></ul><p>tail</p>");
    for (const char* text : {"ul > li:nth-child(2n+1)", "p::before", "a[href", "li:hover"}) {
        auto s = txt::css_selector::parse(text);
        if (s) {
            println("{}: {}", text, s->select(doc).size());
        } else {
            println("{}: {}", text, s.error().message());
        }
    }
}
```

Output:

```text
ul > li:nth-child(2n+1): 2
p::before: sgcl::txt::css_selector: a pseudo-element selects no element (at byte 1 of the selector)
a[href: sgcl::txt::css_selector: ']' or an operator (=, ~=, |=, ^=, $=, *=) expected (at byte 6 of the selector)
li:hover: 0
```

## See also

- [(constructor)](css_selector.md): a selector of the program
- [selector_error](../selector_error/README.md)
- [sgcl::txt::css_selector](README.md)
