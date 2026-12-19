[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::html_render_options

```cpp
#include <sgcl/txt/html_stencil.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct html_render_options {
        size_t max_output = size_t(16) << 20;
        uint64_t max_steps = uint64_t(1) << 24;
        size_t max_depth = 256;
        string nonce;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

The limits of a render of an [html_stencil](html_stencil/README.md) or an
[html_stencil_set](html_stencil_set/README.md) ([stencil_options](stencil_options.md)'s three) and a nonce of the
page's Content Security Policy (CSP 3, `script-src 'nonce-…'`). With a nonce, every `<script>` and `<style>` start
tag the template's own text writes gets `nonce="…"` before its `>`; a tag that has a nonce attribute of its own keeps
it, and a tag in the data is never touched — the data cannot open one.

## How it works

Where the tags are is known when the template is read: the reading of its HTML that settles each field's escaping
also finds each start tag of a script and a style, and marks the place before its `>`. A render writes the nonce at
those places and looks at nothing else of the page: no scan of the output, no copy.

## Member objects

| Field | Description |
|---|---|
| `max_output` | the most bytes of the page, the nonces counted; 16 MiB by default |
| `max_steps` | the most steps walked; 2^24 by default |
| `max_depth` | the most templates called inside one another; 256 by default |
| `nonce` | empty: none written; else 16 to 128 characters of base64 or base64url (`A-Z a-z 0-9 + / = - _`), or the render fails |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page("<script>run()</script><p>{{ . }}</p>");
    auto with = page.render("<script>x()</script>", txt::html_render_options{.nonce = "r4nd0mN0nce12345"});
    println("{}", with.value());
    auto bad = page.render("", txt::html_render_options{.nonce = "short"});
    println("{}", bad.error().message());
    return 0;
}
```

Output:

```text
<script nonce="r4nd0mN0nce12345">run()</script><p>&lt;script&gt;x()&lt;/script&gt;</p>
the nonce is not 16 to 128 characters of base64
```

## See also

- [html_stencil::render](html_stencil/render.md), [html_stencil_set::render](html_stencil_set/render.md)
- [stencil_options](stencil_options.md)
- [sgcl::txt](README.md)
