[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md)

# sgcl::txt::mixin::renderer\<D\>

```cpp
#include <sgcl/txt/mixin/renderer.h>   // or <sgcl/txt.h>

namespace sgcl::txt::mixin {
    template<class D>
    class renderer;
}
```

`sgcl::txt::mixin::renderer<D>` is the provider of [family::renderer](../../family/renderer.md), the templates read
from a source once and rendered with a value many times: [stencil](../../stencil/README.md), and
[html_stencil](../../html_stencil/README.md), which escapes every value for the place of the page it lands in. What
it gives is the question whose answer is the same in both, [parses](parses.md): whether a source is a template at
all, with nothing kept. The class declares the family in its own `families` line; the provider declares nothing.

It has no virtual function and no state of its own. The rest follows what a source may hold and
how a value is written, and stays with the classes: `parse` (the template, or a
[stencil_error](../../stencil_error/README.md)), the constructors from a literal, `render` and `render_to` with and
without the limits of [stencil_options](../../stencil_options.md), and `source`.

## Rules

- **What the class gives.** `D` names itself as the argument (`class stencil : public mixin::renderer<stencil>`),
  declares [family::renderer](../../family/renderer.md) in its own line, and has a static `parse` of a `string`. The
  provider reaches no object of the class: `parses` is static and names `D::parse`. Its constructor checks the class:
  one without it fails to compile with "sgcl::txt::mixin::renderer: the class gives no static parse(source) answering an
  expected, which parses(source) is made of (the contract of family::renderer)".
- **As `parse` answers.** `parses(source)` is the class's `parse(source)`, with the built-in functions alone, kept or
  not: an `html_stencil` refuses a source that `stencil` reads when a field of it has no safe place in the HTML.
- **Not a choice of escaping.** The family says that both are templates, not that either will do for a page:
  [net::http::response_writer::html](../../../net/http/response_writer/html.md) takes an `html_stencil` alone,
  since a `stencil` escapes nothing.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a template keeps its size (one word) and its layout, and its copies stay `noexcept`. The provider's
default constructor is public, its copy constructor and assignment protected, so that it is copied only with its
class. `parses` is a
static function inline in the header that calls the class's own `parse` and drops what it made; it compiles to the
code the classes' own bodies did. It costs what `parse` costs: the source read whole, the template built and let go.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The template that derives the provider and names itself as the argument (`class stencil : public mixin::renderer<stencil>`). It declares [family::renderer](../../family/renderer.md) in its own line and gives a static `parse` of a `string`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [parses](parses.md) | whether a source is a template, with nothing kept (static) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// A template type of the program: a stencil whose page is framed; parses
// comes from the provider over parse
class framed
: public txt::mixin::renderer<framed> {
public:
    using families = sgcl::families<txt::family::renderer>;

    static expected<framed, txt::stencil_error> parse(const string& source) {
        auto s = txt::stencil::parse(source);
        if (!s) {
            return unexpected(s.error());
        }
        return framed(*s);
    }

    string render(const txt::value& data) const {
        return "| " + _stencil.render(data) + " |";
    }

private:
    explicit framed(const txt::stencil& s) : _stencil(s) {}

    txt::stencil _stencil;
};

int main() {
    println("{} {}", framed::parses("Hello, {{ who }}!"), framed::parses("Hello, {{ who"));
    auto page = framed::parse("Hello, {{ who }}!");
    println("{}", page->render(txt::object{{"who", "Ada"}}));
}
```

Output:

```text
true false
| Hello, Ada! |
```

## See also

- [family::renderer](../../family/renderer.md): the contract, and the form a function takes
- [stencil](../../stencil/README.md), [html_stencil](../../html_stencil/README.md): the templates that derive it
- [renderer_set](../renderer_set/README.md): templates that call one another, rendered by name
- [the mixins of txt](../README.md)
