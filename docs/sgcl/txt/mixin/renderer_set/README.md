[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md)

# sgcl::txt::mixin::renderer_set\<D\>

```cpp
#include <sgcl/txt/mixin/renderer_set.h>   // or <sgcl/txt.h>

namespace sgcl::txt::mixin {
    template<class D>
    class renderer_set;
}
```

`sgcl::txt::mixin::renderer_set<D>` is the provider of [family::renderer_set](../../family/renderer_set.md), the
templates that call one another, every file parsed and every call linked once, rendered by name:
[stencil_set](../../stencil_set/README.md), and [html_stencil_set](../../html_stencil_set/README.md), whose files are
[html_stencil](../../html_stencil/README.md)s. What it gives is the form whose body is the same in both,
[render](render.md) of a value of the program through a [view](../../../core/mapper_view/README.md) of its type: the
value made, then the class's own render of it. The class declares the family in its own `families` line; the
provider declares nothing.

It has no virtual function and no state of its own. The rest is each class's own, in the
library: `parse`, `contains` of a name, `names`, `render` of a [value](../../value/README.md) and `render_to`, and
the render of `html_stencil_set` with a nonce.

## Rules

- **What the class gives.** `D` names itself as the argument
  (`class stencil_set : public mixin::renderer_set<stencil_set>`), declares
  [family::renderer_set](../../family/renderer_set.md) in its own line, and has `render` of a name, a `value` and
  `stencil_options`. The provider reaches the class through `self()`, a cast of itself to `D`. Its constructor checks
  the class: one without it fails to compile with
  `sgcl::txt::mixin::renderer_set: the class gives no render(name, value, options) answering expected<string, stencil_error> (the contract of family::renderer_set)`.
- **Beside the class's own.** Each class declares its own `render` of a value and names the provider's with
  `using mixin::renderer_set<D>::render;`, so `set.render(name, data)` is one overload set: a `value` (or what converts to one, an
  [object](../../object/README.md), a number, a string) takes the class's, anything else the provider's.
- **Always within limits.** The render of a value of the program is within
  [stencil_options](../../stencil_options.md), the default ones unless given, as every render of a set is: the files
  are data.
- **Not a choice of escaping.** The family says that both are sets of templates, not that either will do for a
  page: [net::http::response_writer::html](../../../net/http/response_writer/html.md) takes an `html_stencil_set`
  alone, since a `stencil_set` escapes nothing.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a set keeps its size (one word) and its layout, and its copies stay `noexcept`. The provider's
default constructor is public, its copy constructor and assignment protected, so that it is copied only with its
class. The render is a
template inline in the header: it makes the value of the program's object through the view, as
[stencil::render](../../stencil/render.md) does, then calls the class's own render of that value; it compiles to the
code the classes' own bodies did, with no virtual call. Making the value costs one walk of what the view reads.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The set that derives the provider and names itself as the argument (`class stencil_set : public mixin::renderer_set<stencil_set>`). It declares [family::renderer_set](../../family/renderer_set.md) in its own line and gives `render` of a name, a `value` and `stencil_options`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [render](render.md) | writes the page of a template with a value of the program, through a view |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// A set of the program: a site's pages, each rendered from a stencil set; the
// render of a value of the program comes from the provider over the class's own
class site
: public txt::mixin::renderer_set<site> {
public:
    using families = sgcl::families<txt::family::renderer_set>;
    using renderer_set::render;

    explicit site(const txt::stencil_set& pages) : _pages(pages) {}

    expected<string, txt::stencil_error> render(string_view name, const txt::value& data,
                                                const txt::stencil_options& options = {}) const {
        return _pages.render(name, data, options);
    }

private:
    txt::stencil_set _pages;
};

struct user {
    string name;
    int age = 0;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("age", age);
    }
};

int main() {
    txt::stencil_files files;
    files.insert_or_assign("card", "{{ .name }}, {{ .age }}");
    site pages(txt::stencil_set::parse(files).value());
    println("{}", pages.render("card", txt::object{{"name", "Ada"}, {"age", 36}}).value());
    println("{}", pages.render("card", user{"Grace", 45}).value());
}
```

Output:

```text
Ada, 36
Grace, 45
```

## See also

- [family::renderer_set](../../family/renderer_set.md): the contract, and the form a function takes
- [stencil_set](../../stencil_set/README.md), [html_stencil_set](../../html_stencil_set/README.md): the sets that
  derive it
- [renderer](../renderer/README.md): one template
- [the mixins of txt](../README.md)
