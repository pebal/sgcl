[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::html_stencil_set

```cpp
#include <sgcl/txt/stencil_set.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class html_stencil_set
    : public mixin::renderer_set<html_stencil_set> {
    public:
        using families = sgcl::families<family::renderer_set>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

The [stencil_set](../stencil_set/README.md) of HTML: each file an [html_stencil](../html_stencil/README.md), every
field escaped for its place in the page, and a template called from a place read in that place — a partial written in
text and in an attribute's value escapes its fields for each — as Go's `html/template` reads a template called from a
context. A render may write a page's Content Security Policy nonce into the templates' own `<script>` and `<style>`
tags ([html_render_options](../html_render_options.md)).

## Rules

- Immutable once parsed: a copy shares the parse, and any number of threads render one at once.
- A set takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::html_stencil_set>` and `atomic_ref<txt::html_stencil_set>`, compared by identity.
- A name is looked up in order: the defines of the file being rendered, the defines of the file whose template is
  running, then the files by their names (`"layout.html"`) and the defines of the files whose name begins with `_`
  (shared partials, `"_nav.html"`, `"parts/_nav.html"`). So two pages that each define `content` render through one
  layout's `{{ block "content" . }}` in one set, each with its own: Go's `html/template` keeps one namespace per set,
  where a later define replaces an earlier one and a project clones the layout per page.
- Every call is linked when the set is read: a name no file defines is an error of [parse](parse.md); a file whose
  templates call a name only other pages define parses, and [render](render.md) of it answers that error.
- A render is always within [stencil_options](../stencil_options.md): a set is read from files, which are data.
- A template is read in the HTML context of each call of it and must end in the context it began in: a partial
  cannot open a tag or an attribute that the text after its call closes. After a call in a script, a slash is
  ambiguous (a division or a pattern), as after branches that end differently.

## How it works

[parse](parse.md) reads each file as [html_stencil](../html_stencil/README.md) reads one, then walks the reach of
every file rendered: each template a call enters in a context is read once in that context into a copy of its own
steps, the escaping of each field settled there, so a render looks at no HTML. The copies are at most 16 times the
steps of the files (a set past that is refused), and the walks of a parse at 2^24 templates and calls; the lists
the set keeps are made at their size, as a [stencil_set](../stencil_set/README.md)'s. A render is stencil_set's, a
call picking the copy of its context, and its calls are bounded as a stencil's, the copies' steps counted
([stencil_options](../stencil_options.md#how-it-works)).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](html_stencil_set.md) | an empty set |
| [parse](parse.md) | reads the files and links every call, each in its HTML context |
| [contains](contains.md) | whether a name is a file or a shared define of the set |
| [names](names.md) | the names a render takes |
| [render](render.md) | writes the page of a template with a value, with a nonce or without |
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

One partial in text and in an attribute, each escaped for its place:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("page", "<p title=\"{{ template \"_q\" . }}\">{{ template \"_q\" . }}</p>");
    files.insert_or_assign("_q", "[{{ . }}]");
    auto set = txt::html_stencil_set::parse(files).value();
    println("{}", set.render("page", "<'\">").value());
    return 0;
}
```

Output:

```text
<p title="[&lt;&#39;&#34;&gt;]">[&lt;&#39;&#34;&gt;]</p>
```

## See also

- [stencil_set](../stencil_set/README.md)
- [html_stencil](../html_stencil/README.md): the syntax and the escaping of a file
- [html_render_options](../html_render_options.md): the nonce
- [family::renderer_set](../family/renderer_set.md),
  [mixin::renderer_set](../mixin/renderer_set/README.md): the family it declares and its provider
