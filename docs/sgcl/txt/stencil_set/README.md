[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::stencil_set

```cpp
#include <sgcl/txt/stencil_set.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class stencil_set
    : public mixin::renderer_set<stencil_set> {
    public:
        using families = sgcl::families<family::renderer_set>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

Templates that call one another: a page and the layout it is written through, the partials both share, each a file
of [stencil](../stencil/README.md)'s syntax with `{{ define }}`, `{{ template }}` and `{{ block }}`. The files
come as a [stencil_files](../stencil_files.md) — from a tree by [io::read_text_files](../../io/read_text_files.md),
or kept current while the program is written by [io::watch_text_files](../../io/watch_text_files.md) — and are
read once, every call linked; a page is then rendered by its file's name. It is Go's `text/template` with
`ParseFiles`, but for the lookup of a name, in which the page rendered comes first. For HTML,
[html_stencil_set](../html_stencil_set/README.md).

## Rules

- Immutable once parsed: a copy shares the parse, and any number of threads render one at once.
- A set takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::stencil_set>` and `atomic_ref<txt::stencil_set>`, compared by identity.
- A name is looked up in order: the defines of the file being rendered, the defines of the file whose template is
  running, then the files by their names (`"layout.html"`) and the defines of the files whose name begins with `_`
  (shared partials, `"_nav.html"`, `"parts/_nav.html"`). So two pages that each define `content` render through one
  layout's `{{ block "content" . }}` in one set, each with its own: Go's `html/template` keeps one namespace per set,
  where a later define replaces an earlier one and a project clones the layout per page.
- Every call is linked when the set is read: a name no file defines is an error of [parse](parse.md); a file whose
  templates call a name only other pages define parses, and [render](render.md) of it answers that error.
- A render is always within [stencil_options](../stencil_options.md): a set is read from files, which are data.

## How it works

[parse](parse.md) reads each file into the steps of a template, its defines and blocks into templates of their own,
and links every call: the set numbers each name once, links a call to its own file's define or to the set's name,
and walks the reach of every file rendered once (all its entries together) to find the calls a page cannot link;
the walks of a parse are bounded at 2^24 templates and calls. The lists the set keeps (each file's defines, the
entries, the calls) are managed memory, each made at the size read from the programs rather than grown by
doubling, so none leaves a smaller list behind for the collector. A render walks the steps as a
[stencil](../stencil/README.md) does; a call looks up the rendered file's defines (a binary search among a few) and
goes on in the template it leads to with a frame of the render's own room, never of the C++ stack, so a template
that calls itself costs a small record a level, its depth and the blocks it holds open bounded as a stencil's, the
steps of all the set's files counted ([stencil_options](../stencil_options.md#how-it-works)).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](stencil_set.md) | an empty set |
| [parse](parse.md) | reads the files and links every call, or says where and why one is wrong |
| [contains](contains.md) | whether a name is a file or a shared define of the set |
| [names](names.md) | the names a render takes |
| [render](render.md) | writes the page of a template with a value |
| [render_to](render_to.md) | writes it into room the caller lends |

#### From txt::mixin::renderer_set

The render whose body is the same in every set of templates
([mixin::renderer_set](../mixin/renderer_set/README.md)), in one overload set with the class's own.

| Function | Description |
|---|---|
| [render](../mixin/renderer_set/render.md) | writes the page of a template with a value of the program, through a view |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two are one parse |

## Example

A layout, two pages, a shared partial:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("layout", "== {{ block \"title\" . }}Untitled{{ end }} ==\n{{ block \"body\" . }}{{ end }}");
    files.insert_or_assign("welcome", "{{ define \"title\" }}Welcome{{ end }}"
                                      "{{ define \"body\" }}Hello, {{ template \"name\" . }}!{{ end }}"
                                      "{{ template \"layout\" . }}");
    files.insert_or_assign("_parts", "{{ define \"name\" }}{{ first }} {{ last }}{{ end }}");
    auto set = txt::stencil_set::parse(files).value();
    println("{}", set.render("welcome", txt::object{{"first", "Ada"}, {"last", "Lovelace"}}).value());
    return 0;
}
```

Output:

```text
== Welcome ==
Hello, Ada Lovelace!
```

## See also

- [html_stencil_set](../html_stencil_set/README.md): the same for HTML
- [stencil](../stencil/README.md): the syntax of a file
- [stencil_files](../stencil_files.md): the files
- [io::read_text_files](../../io/read_text_files.md), [io::watch_text_files](../../io/watch_text_files.md)
- [family::renderer_set](../family/renderer_set.md),
  [mixin::renderer_set](../mixin/renderer_set/README.md): the family it declares and its provider
