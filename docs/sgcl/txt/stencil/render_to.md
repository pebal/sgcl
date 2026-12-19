[sgcl](../../README.md) › [txt](../README.md) › [stencil](README.md)

# sgcl::txt::stencil::render_to

```cpp
size_t render_to(span<char> buffer, const value& data) const;                       // (1)
expected<size_t, stencil_error> render_to(span<char> buffer, const value& data,     // (2)
                                          const stencil_options& options) const;
```

1. Writes the page of `data` into memory the caller lends, as [render](render.md) writes it: what fits is written and
   the whole size comes back, whether or not it fitted — the contract of [format_to](../format_to.md) — so a caller
   may ask with an empty buffer and then size one.
2. The same within the limits of `options` ([stencil_options](../stencil_options.md)), for a template read from
   outside the program: a page that would pass `max_output` bytes, a walk of more than `max_steps` steps or calls of
   templates past `max_depth` or the bound of open blocks ([stencil_options](../stencil_options.md#how-it-works))
   stops there and answers a [stencil_error](../stencil_error/README.md) saying which; the page up to and including the
   step that passed the limit has been written into `buffer` as far as it holds, so the buffer may hold more than
   `max_output` bytes.

- (1–2) The room is not grown and nothing is allocated for the page: each step is written once.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the memory to write into; may be empty |
| `data` | the values |
| `options` | the most bytes of the page and the most steps walked |

## Return value

- (1) The size of the whole page in bytes; when it is larger than `buffer`, only the first `buffer.size()` bytes were
  written.
- (2) The same, or a [stencil_error](../stencil_error/README.md) as [render](render.md) (2) answers it.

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
    txt::stencil row("{{ name:<6 }}|{{ score:>5.1f }}");
    char room[32];
    for (auto [name, score] : {pair{"Ada", 91.5}, pair{"Alan", 88.0}}) {
        size_t n = row.render_to(room, txt::object{{"name", name}, {"score", score}});
        println("{} ({} bytes)", std::string_view(room, n), n);
    }
    return 0;
}
```

Output:

```text
Ada   | 91.5 (12 bytes)
Alan  | 88.0 (12 bytes)
```

Within limits, the room as the most the page may take:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil row("{{ name:<6 }}|{{ score:>5.1f }}");
    char room[32];
    txt::value data = txt::object{{"name", "Ada"}, {"score", 91.5}};
    for (size_t most : {sizeof room, size_t(8)}) {
        auto n = row.render_to(room, data, txt::stencil_options{.max_output = most});
        if (n) {
            println("{} ({} bytes)", std::string_view(room, *n), *n);
        } else {
            println("{}", n.error().message());
        }
    }
    return 0;
}
```

Output:

```text
Ada   | 91.5 (12 bytes)
the page is longer than max_output
```

## See also

- [render](render.md): into a string
- [stencil_options](../stencil_options.md): the limits of (2)
- [sgcl::txt::stencil](README.md)
