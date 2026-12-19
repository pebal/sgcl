[sgcl](../../README.md) › [txt](../README.md) › [html_document](README.md)

# sgcl::txt::html_document::select

```cpp
vector<html_node> select(string_view selector) const;
```

The elements of the document that match a selector the program writes, in document order:
`root().select(selector)` ([html_node::select](../html_node/select.md)).

## Parameters

| Parameter | Description |
|---|---|
| `selector` | a selector the program writes, a list with `,` |

## Return value

The matching elements, in document order.

## Complexity

As [html_node::select](../html_node/select.md).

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
    println(doc.select("a").size());
}
```

Output:

```text
3
```

## See also

- [select_first](select_first.md)
- [html_node::select](../html_node/select.md)
- [css_selector](../css_selector/README.md)
- [sgcl::txt::html_document](README.md)
