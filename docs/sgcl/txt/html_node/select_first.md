[sgcl](../../README.md) › [txt](../README.md) › [html_node](README.md)

# sgcl::txt::html_node::select_first

```cpp
html_node select_first(string_view selector) const;
```

The first descendant element that matches the selector: `css_selector(selector).select_first(*this)`.

## Parameters

| Parameter | Description |
|---|---|
| `selector` | a selector the program writes, a list with `,` |

## Return value

The element, or the empty node.

## Complexity

Reading the selector, then linear in the part of the subtree before the element.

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
    println(doc.select_first("#menu").select_first(".new").text());
}
```

Output:

```text
B
```

## See also

- [select](select.md)
- [sgcl::txt::html_node](README.md)
