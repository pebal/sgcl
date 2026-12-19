[sgcl](../../README.md) › [txt](../README.md) › [html_node](README.md)

# sgcl::txt::html_node::matches

```cpp
bool matches(string_view selector) const;
```

Whether this element matches the selector, by its place in the document: `Element.matches`. A node that is not an element matches nothing.

## Parameters

| Parameter | Description |
|---|---|
| `selector` | a selector the program writes, a list with `,` |

## Return value

`true` when it matches.

## Complexity

Reading the selector, then matching one element.

## Exceptions

`bad_expected_access<selector_error>` with [css_selector::parse](../css_selector/parse.md)'s message when the text is not a selector,
and where the match finds less than the library's reserve of the thread's stack left
([css_selector, the stack](../css_selector/README.md#rules)): nothing of the result is returned. How deep a small stack
holds depends on the build.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto doc = txt::html_document::parse(
        "<ul id=menu><li class=item><a href=/a>A</a></li><li class=\"item new\"><a>B</a></li>"
        "<li class=item><a href=/c lang=pl>C</a></li></ul><p>tail</p>");
    auto b = doc.select_first(".new");
    println("{} {} {}", b.matches("li"), b.matches("ul > :nth-child(2)"), b.matches(":first-child"));
}
```

Output:

```text
true true false
```

## See also

- [select](select.md)
- [sgcl::txt::html_node](README.md)
