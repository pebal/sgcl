[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::css_selector

```cpp
css_selector() noexcept;                      // (1)
explicit css_selector(const string& text);    // (2)
```

1. An empty selector, which holds none: `!s`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call; it is given a selector by an assignment.
2. Reads a selector the program itself writes, as [parse](parse.md) reads it; a malformed one throws, with `parse`'s
   message (DESIGN 234). A selector from outside the program is parsed, and its error is a value.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the selector, a list of selectors with `,` |

## Complexity

- (1) Constant.
- (2) Linear in the length of the text.

## Exceptions

- (2) `bad_expected_access<selector_error>` with `parse`'s message when the text is not a selector.
- (1) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto doc = txt::html_document::parse(
        "<ul id=menu><li class=item><a href=/a>A</a></li><li class=\"item new\"><a>B</a></li>"
        "<li class=item><a href=/c lang=pl>C</a></li></ul><p>tail</p>");
    txt::css_selector items("li.item");
    println("{} {}", items.select(doc).size(), items.text());
}
```

Output:

```text
3 li.item
```

## See also

- [parse](parse.md)
- [sgcl::txt::css_selector](README.md)
