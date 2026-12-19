[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::link_style

```cpp
#include <sgcl/txt/html_text.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class link_style : uint8_t { footnotes, inline_url, text_only };
}
```

How [html_to_text](html_to_text.md) writes a link (an `a` with an `href`). A link whose text is its URL, an anchor in
the page (`#…`) and a `javascript:` one are written as their text alone in each style; one URL linked twice is one
note.

| Value | Description |
|---|---|
| `footnotes` | `text [1]`, and `[1] https://…` at the end of the text, after an empty line |
| `inline_url` | `text <https://…>` |
| `text_only` | the text alone |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string page = "<p>See <a href='https://a.org/'>this</a>.</p>";
    for (auto s : {txt::link_style::footnotes, txt::link_style::inline_url, txt::link_style::text_only}) {
        print("{}", txt::html_to_text(page, {.links = s}));
    }
    return 0;
}
```

Output:

```text
See this [1].

[1] https://a.org/
See this <https://a.org/>.
See this.
```

## See also

- [html_to_text](html_to_text.md), [html_text_options](html_text_options.md)
