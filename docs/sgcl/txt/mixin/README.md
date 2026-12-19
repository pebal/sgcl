[sgcl](../../README.md) › [txt](../README.md) › mixin

# sgcl::txt::mixin

```cpp
#include <sgcl/txt/mixin/matcher.h>         // namespace sgcl::txt::mixin; or <sgcl/txt.h>
#include <sgcl/txt/mixin/prepared_text.h>   // namespace sgcl::txt::mixin; or <sgcl/txt.h>
#include <sgcl/txt/mixin/renderer.h>        // namespace sgcl::txt::mixin; or <sgcl/txt.h>
#include <sgcl/txt/mixin/renderer_set.h>    // namespace sgcl::txt::mixin; or <sgcl/txt.h>
```

The types of txt that do one thing with one meaning form families ([the families of txt](../family/README.md)): the
patterns prepared once and asked of many texts, the texts prepared once and asked about many patterns, the templates
and the sets of templates, and two families of ranges. A **mixin** of txt is a **provider**: a base class its members
name themselves as the argument of (`class regex : public mixin::matcher<regex>`), which carries the methods whose
body is the same in the members, once — `contains` of the patterns whose `find` answers with an `optional`,
`contains` of a prepared text, `parses` of a template, the render of a value of the program through a view in a set
of templates. It is the pattern of the [mixins of core](../../core/mixin/README.md) and of
[hash](../../hash/mixin/README.md): a flat CRTP base, no virtual method, no state.

A provider declares nothing: the class lists its family in its own line,
`using families = sgcl::families<txt::family::matcher>;`, and that line, with the contract, is what a function asks
for ([req::declares](../../core/req/declares.md)). The two families of ranges, [occurrences](../family/occurrences.md)
and [segments](../family/segments.md), have no provider of txt: the walk follows its member — what a match is, the
rule that ends a piece — and the questions about the elements are core's
[mixin::container_ops](../../core/mixin/container_ops/README.md), which every range derives.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [matcher](matcher/README.md) and [prepared_text](prepared_text/README.md) the class's
  `find`, [renderer](renderer/README.md) the static `D::parse`, [renderer_set](renderer_set/README.md) the class's
  `render` of a [value](../value/README.md). Each provider's constructor checks, where the class is complete, that
  the class gives what the provider calls, and a class that does not fails to compile with a message naming the
  provider, the missing member and the family's contract ("sgcl::txt::mixin::renderer: the class gives no static
  parse(source) answering an expected, …"): each provider's page gives its message.
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name: `searcher`, `regex` and `regex_set` declare their own `contains`, and a set of
  templates keeps its own `render` of a value and names the provider's beside it with a using-declaration, so
  `set.render(name, data)` is one overload set whatever `data` is.
- **One kind at a time.** A prepared text's `contains` of a prepared pattern takes the member's own kind, its
  `searcher_type`: a [fold_searcher](../fold_searcher/README.md) for a [folded_text](../folded_text/README.md), a
  [collated_searcher](../collated_searcher/README.md) for a [collated_text](../collated_text/README.md);
  `folded_text(t).contains(txt::normalized_searcher(p))` does not compile.
- **An empty base.** A member keeps its size, its layout and its manners: its copies and moves are as `noexcept` as
  they were, and the methods a provider carries are inline in its header, compiled to the code the members' own
  bodies were. The provider's default constructor is public, its copy constructor and assignment protected, so that
  a provider is never copied apart from its class.
- **A derived class** derives the provider through its base, `mixin::matcher<regex>` for a class derived from a
  `regex`, and inherits the base's line: it is a member where it still meets the contract, and the provider's
  methods serve it. One derived from a `stencil` is no renderer: its `parse` gives a `stencil`.
- **Written with `txt::`.** The providers stand in `sgcl::txt::mixin`, beside core's `sgcl::mixin`: under
  `using namespace sgcl;` they are `txt::mixin::matcher`. A file that also writes `using namespace sgcl::txt;` finds a
  bare `mixin::` ambiguous, and writes `txt::mixin::` in full.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [matcher](matcher/README.md) | `sgcl/txt/mixin/matcher.h` | `contains` of a text as the class's `find` from the start; the provider of [family::matcher](../family/matcher.md) |
| [prepared_text](prepared_text/README.md) | `sgcl/txt/mixin/prepared_text.h` | `contains` of a pattern, prepared or as a text, as the class's `find` from the start; the provider of [family::prepared_text](../family/prepared_text.md) |
| [renderer](renderer/README.md) | `sgcl/txt/mixin/renderer.h` | the static `parses` of a source, as the class's `parse`; the provider of [family::renderer](../family/renderer.md) |
| [renderer_set](renderer_set/README.md) | `sgcl/txt/mixin/renderer_set.h` | `render` of a value of the program through a view, as the class's `render` of a value; the provider of [family::renderer_set](../family/renderer_set.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [collated_text](../collated_text/README.md) | prepared_text | `contains` of a `collated_searcher` and of a text |
| [fold_searcher, normalized_searcher](../fold_searcher/README.md) | matcher | `contains` |
| [folded_text, normalized_text](../folded_text/README.md) | prepared_text | `contains` of its `searcher_type` and of a text |
| [html_stencil](../html_stencil/README.md) | renderer | `parses` |
| [html_stencil_set](../html_stencil_set/README.md) | renderer_set | `render` of a value of the program through a view |
| [multi_searcher](../multi_searcher/README.md) | matcher | `contains` |
| [regex](../regex/README.md), [regex_set](../regex_set/README.md), [searcher](../searcher/README.md) | matcher | nothing: each has its own `contains` |
| [stencil](../stencil/README.md) | renderer | `parses` |
| [stencil_set](../stencil_set/README.md) | renderer_set | `render` of a value of the program through a view |

## See also

- [the families of txt](../family/README.md): the contracts, and what each class declares
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers, and
  [mixin::container_ops](../../core/mixin/container_ops/README.md), which the ranges of txt derive beside their own
- [sgcl::txt](../README.md)
- `tests/txt/families.cpp`: the families both ways, the sizes, and the providers' methods against the classes' `find`
  and `parse`
