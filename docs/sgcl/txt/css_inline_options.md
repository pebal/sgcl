[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::css_inline_options

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct css_inline_options {
        bool keep_style_elements = true;
        bool remove_classes = false;
    };
}
```

What [inline_css](inline_css.md) does beside writing the style attributes.

## Member objects

| Field | Description |
|---|---|
| `keep_style_elements` | what cannot be inlined (`@media`, `:hover`, a pseudo-element) kept in a `<style>` at the head's end; false: dropped |
| `remove_classes` | the classes no rule left in a `<style>` uses (a rule kept, a page's `<style>` not inlined) dropped from the `class` attributes, their rules being inlined; an attribute left with none dropped |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string page = "<p class=k>x</p>";
    println("{}", txt::inline_css(page, "p { color: red } p:hover { color: blue }",
                                  {.keep_style_elements = false, .remove_classes = true}));
    return 0;
}
```

Output:

```text
<html><head></head><body><p style="color: red;">x</p></body></html>
```

## See also

- [inline_css](inline_css.md)
