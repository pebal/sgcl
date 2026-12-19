[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md) › [renderer](README.md)

# sgcl::txt::mixin::renderer\<D\>::parses

```cpp
static bool parses(const string& source) noexcept;
```

Whether `source` is a template, read with the six functions every template has, and nothing kept: for a program that
reads a directory of them at startup and wants to say which one is broken before it needs any of them. It is the
class's `parse(source)`, kept or not — [stencil::parse](../../stencil/parse.md),
[html_stencil::parse](../../html_stencil/parse.md) — so an `html_stencil` also asks that every field have a safe
place in the HTML around it.

## Parameters

| Parameter | Description |
|---|---|
| `source` | the text of the template |

## Return value

`true` when the class's `parse` would give a template.

## Complexity

Linear in the length of `source`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    sorted_map<string, string> files = {{"letter.txt", "Dear {{ name }},"},
                                        {"report.txt", "{{ range rows }}{{ . }}"}};
    for (auto& [name, source] : files) {
        println("{}: {}", name, txt::stencil::parses(source) ? "ok" : "broken");
    }
    return 0;
}
```

Output:

```text
letter.txt: ok
report.txt: broken
```

A field of an `html_stencil` must land where it can be escaped; one inside an attribute the template never closes
cannot:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{} {}", txt::html_stencil::parses("<b>{{ x }}</b>"),
            txt::html_stencil::parses("<a href=\"{{ x }}"));
    println("{}", txt::stencil::parses("<a href=\"{{ x }}"));
}
```

Output:

```text
true false
true
```

## See also

- [stencil::parse](../../stencil/parse.md), [html_stencil::parse](../../html_stencil/parse.md): the template, or where
  and why it is not one
- [sgcl::txt::mixin::renderer\<D\>](README.md)
