[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::parse

```cpp
static expected<mime, error> parse(string_view text) noexcept;
```

A media type of [RFC 2045](https://www.rfc-editor.org/rfc/rfc2045) §5.1: `type/subtype` and `; name=value` for each
parameter, white space around each part, a value a token or a quoted string in which a backslash quotes the
character after it; a `;` at the end is taken. The parameters of
[RFC 2231](https://www.rfc-editor.org/rfc/rfc2231): continuations, `title*0`, `title*1`, joined in the order of
their numbers, and the extended form, `name*=utf-8''%C5%BC`, decoded when its charset is UTF-8 or US-ASCII (one of
another charset is left out, as Go leaves it); an extended value wins over a plain one of the same name. The same
parameter given twice with the same value is taken once.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text of a Content-Type |

## Return value

The type, or the [error](../error/README.md) with its offset: `syntax` for a type or a subtype that is no token, no
`/`, a parameter without its name, its `=` or its value, a value that is no token, a line break in a quoted value;
`unexpected_end` for a quote not closed; `duplicate_key` for a parameter given twice with two values.

## Complexity

O(m log n), m the size of the text and n the number of its parameters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto t = encoding::mime::parse("application/x-stuff; title*0*=us-ascii'en'This%20is%20; title*1=\"fun\"");
    println("{}: {}", t->essence(), *t->param("title"));
    for (const char* bad : {"text", "text/html; a", "text/html; a=1; a=2", "text/html; a=\"open"}) {
        println(encoding::mime::parse(bad).error().message());
    }
}
```

Output:

```text
application/x-stuff: This is fun
offset 4: expected '/' after the type
offset 12: expected '=' after the name of a parameter
offset 16: the parameter 'a' named twice
offset 18: a quoted value without its closing quote
```

## See also

- [to_string](to_string.md)
- [essence_of](essence_of.md)
- [sgcl::encoding::mime](README.md)
