[sgcl](../../README.md) › [txt](../README.md) › [html_node](README.md)

# sgcl::txt::html_node::select

```cpp
vector<html_node> select(string_view selector) const;
```

The descendant elements of this node that match the selector, in document order: `css_selector(selector).select(*this)` ([css_selector](../css_selector/README.md)). The selector is a literal of the program; one that comes from outside is read by [css_selector::parse](../css_selector/parse.md), whose error is a value.

## Parameters

| Parameter | Description |
|---|---|
| `selector` | a selector the program writes, a list with `,` |

## Return value

The matching elements, in document order.

## Complexity

Reading the selector, then linear in the size of the subtree times the cost of matching an element.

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
    for (auto a : doc.select("li.item > a[href]")) {
        println(*a.attribute("href"));
    }
}
```

Output:

```text
/a
/c
```

## See also

- [select_first](select_first.md), [matches](matches.md)
- [css_selector](../css_selector/README.md)
- [sgcl::txt::html_node](README.md)
