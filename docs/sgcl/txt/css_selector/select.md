[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::select

```cpp
vector<html_node> select(const html_node& scope) const;      // (1)
vector<html_node> select(const html_document& doc) const;    // (2)
```

The descendant elements that match, in document order, each once.

1. Below `scope`, which `:scope` is: an element, or the document node, where `:scope` is the root element.
2. Below the document's root: `select(doc.root())`.

An element matches by its whole place in the document, ancestors above `scope` included. A template's contents
are not searched.

## Parameters

| Parameter | Description |
|---|---|
| `scope` | the node below which the elements are looked for |
| `doc` | the document |

## Return value

The matching elements, in document order; empty when there is none, and for the empty node.

## Complexity

Linear in the size of the subtree times the compounds of the selector (the walks of the combinators and of a
`:has` of one compound remembered, as the [class's page](README.md#complexity) says); a `:has` of several
compounds adds, once for each element it is asked of, the subtree below it or the siblings after it and their
subtrees.

## Exceptions

- `std::logic_error` on an empty selector (default-constructed).
- `bad_expected_access<selector_error>` where the match finds less than the library's reserve of the thread's stack
  left ([the stack](README.md#rules)); how deep a small stack holds depends on the build.

Nothing of the result is returned; the selector is unchanged.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto doc = txt::html_document::parse(
        "<ul id=menu><li class=item><a href=/a>A</a></li><li class=\"item new\"><a>B</a></li>"
        "<li class=item><a href=/c lang=pl>C</a></li></ul><p>tail</p>");
    txt::css_selector linked("li:has(a[href])");
    for (auto li : linked.select(doc)) {
        println(li.text());
    }
    auto menu = doc.select_first("#menu");
    println(txt::css_selector(":scope > li").select(menu).size());
}
```

Output:

```text
A
C
3
```

## See also

- [select_first](select_first.md)
- [html_node::select](../html_node/select.md)
- [sgcl::txt::css_selector](README.md)
