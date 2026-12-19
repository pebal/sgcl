[sgcl](../../README.md) › [txt](../README.md) › [css_selector](README.md)

# sgcl::txt::css_selector::select_first

```cpp
html_node select_first(const html_node& scope) const;      // (1)
html_node select_first(const html_document& doc) const;    // (2)
```

The first element [select](select.md) would give, the walk stopping there: `querySelector`.

1. Below `scope`.
2. Below the document's root.

## Parameters

| Parameter | Description |
|---|---|
| `scope` | the node below which the element is looked for |
| `doc` | the document |

## Return value

The element, or the empty node when none matches.

## Complexity

Linear in the part of the subtree before the element.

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
    auto a = txt::css_selector("a[lang|=pl]").select_first(doc);
    println("{} {}", a.text(), bool(txt::css_selector("table").select_first(doc)));
}
```

Output:

```text
C false
```

## See also

- [select](select.md)
- [sgcl::txt::css_selector](README.md)
