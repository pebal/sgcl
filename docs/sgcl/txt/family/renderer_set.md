[sgcl](../../README.md) › [txt](../README.md) › [family](README.md)

# sgcl::txt::family::renderer_set

```cpp
#include <sgcl/txt/family.h>   // or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct renderer_set;  // render(name, value) const -> expected<string, stencil_error>
}
```

The family of the templates that call one another, every file parsed and every call linked once, rendered by name:
whatever renders one of its templates with a [value](../value/README.md) or says why it cannot, and declares the
family in one line. Its members are [stencil_set](../stencil_set/README.md) and
[html_stencil_set](../html_stencil_set/README.md), whose files are [html_stencil](../html_stencil/README.md)s. How
the set is parsed and what its templates escape are the member's. The family is static: a function over it takes the
full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<txt::family::renderer_set> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `render(name, data)` | `render(string_view, const value&) const`, exactly `expected<string, stencil_error>` | the template `name` (a file, or a define of a shared file) rendered with the value; an error when the set holds no such template or a limit is reached | required | the template's steps over the value |

`parse`, `contains` of a name, `names()`, `render` with the options' limits and `render_to` are each class's own, not
the family's.

## Implications

`renderer_set` implies nothing and is implied by nothing; a set is not a [renderer](renderer.md).

## Provider

[mixin::renderer_set\<D\>](../mixin/renderer_set/README.md) gives the [render](../mixin/renderer_set/render.md) of a
value of the program through a view of its type: the value made, then the class's `render` of it.

The provider's constructor checks the class: one without a `render` of a name, a `value` and `stencil_options` fails to
compile with "sgcl::txt::mixin::renderer_set: the class gives no render(name, value, options) answering
expected\<string, stencil_error\> (the contract of family::renderer_set)".

## Value

None. Nothing in the library keeps a set whose type it does not know.

## The form of a function

- A function over any set takes the full class, `const req::declares<txt::family::renderer_set> auto& s`, and calls
  `s.render(name, data)`; the class's own member or its provider's runs, a static call, and nothing is made at the
  call.
- The family says that both are sets of templates, not that either will do where a page is sent: a function that
  writes HTML asks for an [html_stencil_set](../html_stencil_set/README.md) by name, since a `stencil_set` escapes
  nothing.
- A test checks membership with `static_assert(req::declares<T, txt::family::renderer_set>)`, and its negation for a
  type outside the family: a [stencil](../stencil/README.md), a class of the program with `render` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<txt::family::renderer_set>;`, and the `render` of a name
and a value; every function of the form above takes it then.

## Satisfied by

- [stencil_set](../stencil_set/README.md), [html_stencil_set](../html_stencil_set/README.md), and a class derived
  from either;
- a class with the line and `render`.

Not by one template ([stencil](../stencil/README.md), a [renderer](renderer.md)), nor by the files of a set
([stencil_files](../stencil_files.md)), nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// Any set of templates: one page rendered, or why not
void page(const req::declares<txt::family::renderer_set> auto& set, const string& name) {
    auto text = set.render(name, txt::object{{"who", "<Ann>"}});
    if (text) {
        println("{}", text.value());
    } else {
        println("{}: {}", name, text.error().message());
    }
}

int main() {
    txt::stencil_files files;
    files.insert_or_assign("_footer", "{{ define \"footer\" }}(c){{ end }}");
    files.insert_or_assign("home", "Hi {{ .who }} {{ template \"footer\" }}");
    page(txt::stencil_set::parse(files).value(), "home");
    page(txt::html_stencil_set::parse(files).value(), "home");
    println("{} {}", req::declares<txt::html_stencil_set, txt::family::renderer_set>,
            req::declares<txt::stencil, txt::family::renderer_set>);
}
```

Output:

```text
Hi <Ann> (c)
Hi &lt;Ann&gt; (c)
true false
```

## See also

- [The families of txt](README.md)
- [mixin::renderer_set](../mixin/renderer_set/README.md): the render of a value of the program
- [renderer](renderer.md): one template
- [req::declares](../../core/req/declares.md)
