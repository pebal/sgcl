[sgcl](../../README.md) › [txt](../README.md) › [family](README.md)

# sgcl::txt::family::renderer

```cpp
#include <sgcl/txt/family.h>   // or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct renderer;  // static parse(source), static parses(source) -> bool, render(value) const -> string
}
```

The family of the templates read from a source once and rendered with a value many times: whatever reads its source
into a template or says why it cannot, renders the template with a [value](../value/README.md), and declares the
family in one line. Its members are [stencil](../stencil/README.md), which writes every value as it is, and
[html_stencil](../html_stencil/README.md), which escapes every value for the place of the page it lands in. What a
source may hold and how a value is written are the member's. The family is static: a function over it takes the full
class and calls its operations through its own type.

## Contract

What a function over the class may call: `parse` and `parses` of the type, `render` of a `const` object.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `T::parse(source)` | `static parse(const string&)`, exactly `expected<T, stencil_error>` | the template read from its source, or why the source is none | required | linear in the source |
| `T::parses(source)` | `static parses(const string&)`, exactly `bool` | whether a source is a template at all, nothing kept | required; [mixin::renderer](../mixin/renderer/README.md) gives it over `parse` | as `parse` |
| `render(data)` | `render(const value&) const`, exactly [string](../../core/string/README.md) | the template rendered with the value, unbounded | required | the template's steps over the value |

`parse` with functions, the constructors from a literal, `render` of a value of the program through a view or within
the options' limits, `render_to` and `source()` are each class's own, not the family's. `parse` and `parses` are
`noexcept` in both members; the contract does not ask it.

## Implications

`renderer` implies nothing and is implied by nothing; a template is not a [renderer_set](renderer_set.md).

## Provider

[mixin::renderer\<D\>](../mixin/renderer/README.md) gives the static [parses](../mixin/renderer/parses.md),
`D::parse` of the source, kept or not.

The provider's constructor checks the class: one without a static `parse` fails to compile with
"sgcl::txt::mixin::renderer: the class gives no static parse(source) answering an expected, which parses(source) is made
of (the contract of family::renderer)".

## Value

None. Nothing in the library keeps a template whose type it does not know.

## The form of a function

- A function over any template object takes the full class, `const req::declares<txt::family::renderer> auto& t`,
  and calls `t.render(data)`. One that asks the type, as a check of sources at startup does, names it as a template
  parameter, `template<class R> requires req::declares<R, txt::family::renderer>`, and calls `R::parses(source)` or
  `R::parse(source)`. The class's own member or its provider's runs, a static call, and nothing is made at the call.
- The family says that both are templates, not that either will do where a page is sent: a function that writes
  HTML asks for an [html_stencil](../html_stencil/README.md) by name, since a `stencil` escapes nothing.
- A test checks membership with `static_assert(req::declares<T, txt::family::renderer>)`, and its negation for a type
  outside the family: a [stencil_set](../stencil_set/README.md), a class of the program with the members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<txt::family::renderer>;`, a static `parse` that gives
the class itself, a `render`, and a `parses`, its own or the provider's; every function of the form above takes it
then. Since `parse` must give the class itself, a class derived from a `stencil` is not a member: its `parse` is the
base's.

## Satisfied by

- [stencil](../stencil/README.md), [html_stencil](../html_stencil/README.md);
- a class with the line and the three members.

Not by a set of templates ([stencil_set](../stencil_set/README.md), a [renderer_set](renderer_set.md)), nor by
[message_format](../message_format/README.md), a message of a catalog, nor by a class derived from a member, nor by
a class with the same members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// Any template type: the sources a program reads at startup, each broken one by its number
template<class R>
    requires req::declares<R, txt::family::renderer>
void check(const char* kind, const vector<string>& sources) {
    size_t n = 0;
    for (const string& source : sources) {
        ++n;
        if (!R::parses(source)) {
            println("{} {}: broken", kind, n);
        }
    }
}

// Any template object: rendered with one value
string greet(const req::declares<txt::family::renderer> auto& t) {
    return t.render(txt::object{{"name", "<Ann>"}});
}

int main() {
    check<txt::stencil>("text", {"{{ .name }}", "{{ if .x }}"});
    check<txt::html_stencil>("html", {"<p>{{ .name }}</p>", "<a href='{{ .url }}"});
    println("{}", greet(txt::stencil("Hi {{ .name }}")));
    println("{}", greet(txt::html_stencil("<p>Hi {{ .name }}</p>")));
    println("{} {}", req::declares<txt::stencil, txt::family::renderer>,
            req::declares<txt::stencil_set, txt::family::renderer>);
}
```

Output:

```text
text 2: broken
html 2: broken
Hi <Ann>
<p>Hi &lt;Ann&gt;</p>
true false
```

## See also

- [The families of txt](README.md)
- [mixin::renderer](../mixin/renderer/README.md): the provider of `parses`
- [renderer_set](renderer_set.md): templates that call one another
- [req::declares](../../core/req/declares.md)
