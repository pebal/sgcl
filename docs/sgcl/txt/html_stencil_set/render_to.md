[sgcl](../../README.md) › [txt](../README.md) › [html_stencil_set](README.md)

# sgcl::txt::html_stencil_set::render_to

```cpp
expected<size_t, stencil_error> render_to(span<char> buffer, string_view name, const value& data,
                                          const stencil_options& options = {}) const;
```

Writes the page of the template `name` into `buffer`, as much of it as fits, within the limits of `options`, and
answers its whole size, whether or not it fitted: a caller may ask with an empty buffer and then size one, the
contract of [stencil::render_to](../stencil/render_to.md).

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the room lent |
| `name` | the template rendered |
| `data` | the values |
| `options` | the limits of the render |

## Return value

The page's size, or a [stencil_error](../stencil_error/README.md) as [render](render.md) answers it.

## Complexity

As [render](render.md).

## Exceptions

What a function of the pipeline throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <string_view>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("layout", "<main>{{ block \"content\" . }}nothing{{ end }}</main>");
    files.insert_or_assign("a", "{{ define \"content\" }}A: {{ .v }}{{ end }}{{ template \"layout\" . }}");
    files.insert_or_assign("b", "{{ define \"content\" }}B: {{ .v }}{{ end }}{{ template \"layout\" . }}");
    auto set = txt::html_stencil_set::parse(files).value();
    txt::value data = txt::object{{"v", "<1>"}};
    size_t size = set.render_to(span<char>(), "a", data).value();
    vector<char> room(size);
    set.render_to(room, "a", data);
    println("{} {}", size, std::string_view(room.data(), size));
    return 0;
}
```

Output:

```text
25 <main>A: &lt;1&gt;</main>
```

## See also

- [render](render.md)
- [html_stencil_set](README.md)
