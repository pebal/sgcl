[sgcl](../../README.md) › [txt](../README.md) › [html_stencil](README.md)

# sgcl::txt::html_stencil::render_to

```cpp
size_t render_to(span<char> buffer, const value& data) const;                       // (1)
expected<size_t, stencil_error> render_to(span<char> buffer, const value& data,     // (2)
                                          const stencil_options& options) const;
```

1. Writes the page of `data` into memory the caller lends, as [render](render.md) writes it: what fits is written and
   the whole size comes back, whether or not it fitted — the contract of [format_to](../format_to.md).
2. The same within the limits of `options` ([stencil_options](../stencil_options.md)): a
   [stencil_error](../stencil_error/README.md) where the render reached one; the page up to and including the step
   that passed the limit has been written into `buffer` as far as it holds, so the buffer may hold more than
   `max_output` bytes (of a field whose value's text was too long to be made, spaces).

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the memory to write into; may be empty |
| `data` | the values |
| `options` | the most bytes of the page and the most steps walked |

## Return value

- (1) The size of the whole page in bytes; when it is larger than `buffer`, only the first `buffer.size()` bytes were
  written.
- (2) The same, or a [stencil_error](../stencil_error/README.md) saying which limit the render reached.

## Complexity

As [render](render.md).

## Exceptions

What a function of the pipeline throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page("<b>{{ x }}</b>");
    char room[64];
    size_t n = page.render_to(room, txt::object{{"x", "a < b"}});
    println("{} {}", n, std::string_view(room, n));
}
```

Output:

```text
15 <b>a &lt; b</b>
```

Within limits:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page("<b>{{ x }}</b>");
    char room[64];
    for (size_t most : {sizeof room, size_t(10)}) {
        txt::stencil_options limits{.max_output = most};
        auto n = page.render_to(room, txt::object{{"x", "a < b"}}, limits);
        if (n) {
            println("{} {}", *n, std::string_view(room, *n));
        } else {
            println("{}", n.error().message());
        }
    }
}
```

Output:

```text
15 <b>a &lt; b</b>
the page is longer than max_output
```

## See also

- [render](render.md)
- [stencil_options](../stencil_options.md)
- [sgcl::txt::html_stencil](README.md)
