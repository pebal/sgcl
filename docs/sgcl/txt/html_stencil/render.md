[sgcl](../../README.md) › [txt](../README.md) › [html_stencil](README.md)

# sgcl::txt::html_stencil::render

```cpp
string render(const value& data) const;                                              // (1)
expected<string, stencil_error> render(const value& data,                            // (2)
                                       const stencil_options& options) const;
expected<string, stencil_error> render(const value& data,                            // (3)
                                       const html_render_options& options) const;
```

1. Returns the page of `data`, unbounded: the render of a template the program wrote; its calls stop as
   [stencil::render](../stencil/render.md)'s (the default depth, the bound of open blocks, 2^24 calls).
2. The same within the limits of `options` ([stencil_options](../stencil_options.md)), for a template read from
   outside the program: a render that would pass `max_output` bytes or `max_steps` steps stops there and answers a
   [stencil_error](../stencil_error/README.md) saying which ([stencil::render](../stencil/render.md)).

3. The same within the options' limits, with their nonce written into the template's own `<script>` and `<style>`
   start tags before their `>` (a tag with a nonce of its own keeps it): [html_render_options](../html_render_options.md).
   A nonce that is not 16 to 128 characters of base64 or base64url fails the render.

- (1–3) The page is [stencil](../stencil/README.md)'s, each field escaped for its place as Go's html/template escapes
  it. A URL whose scheme is not http, https or mailto is written `#ZgotmplZ`: every field at a URL's start, until the
  template's text moves past it, is filtered (`href="{{ a }}{{ b }}"` filters both, as in Go), a field the text
  follows with a colon at once must be the whole scheme (`{{ s }}://`), and while a field at the start may still be
  writing the scheme, a field after the text is filtered too. A CSS value holding a quote, a bracket, a semicolon, a
  slash, a backslash, an at or `--`, or `expression` or `-moz-binding`, or beginning with `*`, or ending in `u`, `ur`
  or `url` before the template's `(`, is `ZgotmplZ`, and so is an attribute's name from data that is of a special
  kind or one of Go's unsafe ones (`type`, `value`, `content`, `rel`, …), and a field that finishes a tag's name if
  it is anything but digits (`<h{{ level }}>`). In a script a value is written as JSON: an object in the order its
  fields were set, and a value put inside itself, or deeper than 64 levels, `null`, as is a level where the stack the
  thread has left is under the library's reserve ([value::write](../value/write.md) says how deep that is). A field in an `srcdoc` value is
  escaped twice, as text of the iframe's document and then as the attribute's value. A field piped last through
  `safe_html`, `safe_url`, `safe_attr`, `safe_js` or `safe_css` is trusted in that context: HTML in text (in an
  attribute, its tags stripped; in an `srcdoc`, the document's own markup, escaped once as the value, but text in its
  `title` or `textarea`), a URL as it is (only normalized; in a srcset, its commas `%2c`), an attribute's name and
  value, a script's expression, a CSS value.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the values |
| `options` | (2) the most bytes of the page and the most steps walked; (3) and the nonce |

## Return value

- (1) The page.
- (2–3) The page, or a [stencil_error](../stencil_error/README.md) whose message says which limit the render reached,
  or (3) that the nonce is not one.

## Complexity

Linear in the length of the page; (2–3) at most `max_steps` steps, and `max_output` bytes of page and the one step that
passes it.

## Exceptions

- `length_error` when the page passes 4 GiB, the most a string holds; for (2) only where `max_output` allows such a
  page.
- What a function of the pipeline throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page(
        R"html(<a href="{{ url }}" title="{{ title }}" onclick="go({{ id }})">{{ name }}</a>
<script>var user = {{ user }};</script>)html");
    println("{}", page.render(txt::object{{"url", "javascript:alert(1)"},
                                          {"title", "\" onmouseover=\"x"},
                                          {"id", "7"},
                                          {"name", "<b>Ada</b>"},
                                          {"user", txt::object{{"id", 7}, {"name", "Ada"}}}}));
}
```

Output:

```text
<a href="#ZgotmplZ" title="&#34; onmouseover=&#34;x" onclick="go(&#34;7&#34;)">&lt;b&gt;Ada&lt;/b&gt;</a>
<script>var user = {"id":7,"name":"Ada"};</script>
```

A template read from outside, within limits:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto page = txt::html_stencil::parse("{{ range xs }}<li>{{ . }}</li>{{ end }}");
    if (!page) {
        println("{}", page.error().message());
        return 1;
    }
    txt::value data = txt::object{{"xs", txt::list{"<a>", "b"}}};
    for (size_t most : {100, 10}) {
        auto html = page->render(data, txt::stencil_options{.max_output = most});
        println("{}", html ? *html : html.error().message());
    }
}
```

Output:

```text
<li>&lt;a&gt;</li><li>b</li>
the page is longer than max_output
```

## See also

- [render_to](render_to.md)
- [stencil_options](../stencil_options.md)
- [stencil::render](../stencil/render.md)
- [sgcl::txt::html_stencil](README.md)
