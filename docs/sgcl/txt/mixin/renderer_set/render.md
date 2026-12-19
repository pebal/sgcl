[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md) › [renderer_set](README.md)

# sgcl::txt::mixin::renderer_set\<D\>::render

```cpp
template<class T>
expected<string, stencil_error> render(string_view name, const T& data,
                                       const mapper_view<T>& view = mapper_view<T>(),
                                       const stencil_options& options = {}) const;
```

Writes the page of the template `name` (a file, or a define of a shared file) with a value of the program, read
through a [view](../../../core/mapper_view/README.md) of its type (`mapper_view<T>()` for its default view,
`describe`), as [stencil::render](../../stencil/render.md) reads one: a record a mapping of the view's readable
entries, a computed one by its getter, its containers lists and its maps mappings. The value is made first, then
rendered as the class's own render of a [value](../../value/README.md) renders it —
[stencil_set::render](../../stencil_set/render.md), [html_stencil_set::render](../../html_stencil_set/render.md) —
within the limits of `options` ([stencil_options](../../stencil_options.md)). It takes part only for a type that
does not convert to a `value`; one that does takes the class's render.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the template rendered |
| `data` | the value of the program: `.` and `$` at the top |
| `view` | the view the value is read through |
| `options` | the limits of the render |

## Return value

The page, or a [stencil_error](../../stencil_error/README.md): `no template of that name in the set`, the error of a
call the file's reach cannot link (its file and place), or a limit reached (offset 0).

## Complexity

Linear in what the view reads of `data`, then in the steps walked and the page's length, as the class's render.

## Exceptions

- `logic_error` when the program's code the view's walk runs (a getter, a value form, a text form, a `describe`, the
  text of a map's key) changed what holds the element being read, or a holder above it: a vector or a deque grown or
  shifted, an optional emptied, a variant given another alternative; or a hashed map's or set's count while it is
  walked, as [stencil::render](../../stencil/render.md) (3) says. It is thrown while the value is made, before the
  template is rendered: no page is made and the element is not read again.
- What the program's code the walk runs throws, and what a function of the pipeline throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

struct user {
    string name;
    string password_hash;
    int age = 0;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("age", age);
    }
};

int main() {
    txt::stencil_files files;
    files.insert_or_assign("card", "<b>{{ .name }}</b>, {{ .age }}{{ if .adult }} (adult){{ end }}");
    auto set = txt::html_stencil_set::parse(files).value();
    user ada{"Ada & Co", "$argon2id$v=19$", 36};
    println("{}", set.render("card", ada).value());  // the default view, describe

    auto view = mapper_view<user>({{"name", &user::name},
                                   {"adult", [](const user& u) { return u.age >= 18; }}});
    println("{}", set.render("card", ada, view).value());
}
```

Output:

```text
<b>Ada &amp; Co</b>, 36
<b>Ada &amp; Co</b>,  (adult)
```

## See also

- [stencil_set::render](../../stencil_set/render.md), [html_stencil_set::render](../../html_stencil_set/render.md):
  the render of a `value`, and of `html_stencil_set` with a nonce
- [mapper_view](../../../core/mapper_view/README.md): the view
- [sgcl::txt::mixin::renderer_set\<D\>](README.md)
