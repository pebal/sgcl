[sgcl](../../README.md) › [txt](../README.md) › [stencil_set](README.md)

# sgcl::txt::stencil_set::render

```cpp
expected<string, stencil_error> render(string_view name, const value& data,
                                       const stencil_options& options = {}) const;
```

Writes the page of the template `name` (a file, or a define of a shared file) with `data`, within the limits of
`options` ([stencil_options](../stencil_options.md)).

The render of a value of the program through a [view](../../core/mapper_view/README.md) of its type is the
mixin's, [mixin::renderer_set::render](../mixin/renderer_set/render.md), in one overload set with this one.

## How it works

The render is the walk of [stencil::render](../stencil/render.md) over the file's program; a call looks the name up
in the rendered file's own defines (a few, sorted: a binary search), else takes the template the parse linked, and
goes on in that template's program with a frame of the render's own room — no stack of the C++ program's grows with
the calls, and `max_depth` and the bound of open blocks bound them
([stencil_options](../stencil_options.md#how-it-works)). Each call is a step of `max_steps`.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the template rendered |
| `data` | the values: `.` and `$` at the top |
| `options` | the limits of the render |

## Return value

The page, or a [stencil_error](../stencil_error/README.md): `no template of that name in the set`, the error of a
call the file's reach cannot link (its file and place), or a limit reached (offset 0).

## Complexity

Linear in the steps walked and the page's length, as [stencil::render](../stencil/render.md); a call is logarithmic
in the rendered file's defines.

## Exceptions

What a function of the pipeline throws. The render of a value of the program through a view, in the same overload
set, also throws `logic_error` when the program's code its walk runs changed what holds the element being read, while
the value is made and before the template is rendered ([mixin::renderer_set::render](../mixin/renderer_set/render.md)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("layout", "[{{ block \"content\" . }}nothing{{ end }}]");
    files.insert_or_assign("a", "{{ define \"content\" }}A: {{ .v }}{{ end }}{{ template \"layout\" . }}");
    files.insert_or_assign("b", "{{ define \"content\" }}B: {{ .v }}{{ end }}{{ template \"layout\" . }}");
    auto set = txt::stencil_set::parse(files).value();
    for (const char* page : {"a", "b", "layout"}) {
        println("{}", set.render(page, txt::object{{"v", "<1>"}}).value());
    }
    return 0;
}
```

Output:

```text
[A: <1>]
[B: <1>]
[nothing]
```

## See also

- [render_to](render_to.md)
- [mixin::renderer_set::render](../mixin/renderer_set/render.md): a value of the program through a view
- [stencil_set](README.md)
