[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::matches

```cpp
bool matches(const html_node& element) const;              // (1)
bool matches(const html_node& element, size_t i) const;    // (2)
```

1. Whether the element matches any selector of the list, by its place in the whole document: `Element.matches`.
2. Whether it matches the `i`-th complex selector of the list alone ([size](size.md)); false past `size()`.

- (1–2) A node that is not an element matches nothing.

## Parameters

| Parameter | Description |
|---|---|
| `element` | the element |
| `i` | (2) the complex selector |

## Return value

`true` when it matches.

## Complexity

As matching one element: its ancestors and siblings as the combinators say, linear in them times the compounds of
the selector; a `:has` adds the subtree below, or the siblings after and their subtrees, of each element it is
asked of: the element, or the ancestors and siblings the combinators walk.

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
    txt::css_selector fresh(".new, :nth-child(3)");
    for (auto li : doc.select("li")) {
        println("{} {}", li.text(), fresh.matches(li));
    }
}
```

Output:

```text
A false
B true
C true
```

## See also

- [select](select.md)
- [html_node::matches](../html_node/matches.md)
- [sgcl::txt::css_selector](README.md)
