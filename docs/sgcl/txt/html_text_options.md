[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::html_text_options

```cpp
#include <sgcl/txt/html_text.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct html_text_options {
        size_t width = 78;
        link_style links = link_style::footnotes;
        bool images = true;
        size_t max_output = size_t(16) << 20;
    };
}
```

How [html_to_text](html_to_text.md) writes a page.

## Member objects

| Field | Description |
|---|---|
| `width` | the columns a line is wrapped at (a word wider stays whole on a line of its own); 0: lines are not wrapped; 78 by default |
| `links` | how a link is written ([link_style](link_style.md)); footnotes by default |
| `images` | an image's `alt` as `[alt]`; false: nothing |
| `max_output` | the most bytes of the text: past it the text is cut at a grapheme and ends with `…` and a line feed; 16 MiB by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string page = "<p>A paragraph of words that a short limit cuts.</p>";
    print("{}", txt::html_to_text(page, {.width = 0, .max_output = 24}));
    return 0;
}
```

Output:

```text
A paragraph of words…
```

## See also

- [html_to_text](html_to_text.md)
- [sgcl::txt](README.md)
