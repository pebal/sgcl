[sgcl](../../README.md) › [txt](../README.md) › [html_stencil](README.md)

# sgcl::txt::html_stencil::parse

```cpp
static expected<html_stencil, stencil_error> parse(const string& source) noexcept;         // (1)
static expected<html_stencil, stencil_error> parse(const string& source,                   // (2)
                                                   const stencil_functions& functions);
```

Reads a template from outside the program: [stencil](../stencil/README.md)'s syntax, then its text as HTML, which
gives each field the escaping of its place — text, an attribute's name or value, a URL (its start, its path, its
query), a srcset, an `srcdoc` (text of the iframe's document), JavaScript (an expression, a string, a template
literal, a regular expression) or CSS (a value, a string, a url()). HTML, JavaScript and CSS comments in the text
are dropped from the page, a `<` of the text that begins no tag is written `&lt;`, and the `<` of `</script`, `<!--`
or `<script` inside a script's string, template literal or pattern (after a backslash too, or begun where an action
cuts the text) `\x3C`, as Go writes it.

1. With the six functions every template has and the five `safe_` ones.
2. With a table of the caller's, which the `safe_` functions are added to.

## Parameters

| Parameter | Description |
|---|---|
| `source` | the template |
| `functions` | the functions it may call |

## Return value

The template, or a [stencil_error](../stencil_error/README.md): what [stencil::parse](../stencil/parse.md) refuses,
and where the HTML gives a field no safe place, as Go's html/template refuses it — branches of an `if`, a `with` or a
`range` that leave the page in different contexts, a source that ends inside a tag, an attribute, a script, a style
or a comment, a quote or `<` in an attribute's name, a quote, `<`, `=` or a backtick in an unquoted value, a field
inside the character class of a regular expression, a slash or a URL part that the branches before it leave unknown,
a string's text of a script or a style that ends in a backslash before a field or an action. And where the data could
change what the analysis read, more than Go refuses: a field or the template's text that continues an attribute's
name begun before it, unless that name is an event handler, a URL, a style or a srcset, or the field is piped through
`safe_attr` (a field, but not text, may finish a `data-` or an `aria-` name ending with `-`, `data-{{ k }}`, and
after any other prefix ending with `-` it is refused with a reason of its own), and a URL name that could still
become `srcdoc` or `srcset` (`src{{ k }}`) continued at all; a tag's name that is or could still become `script`,
`style`, `title` or `textarea`, continued by a field or the text after an action (`<scr{{ x }}>`, `<script{{ x }}>`);
a character reference at the end of an attribute's text that what follows it (a field, or text after a block) could
finish, in a script, a style, a srcset, an `srcdoc` or a URL whose scheme the text before it has not settled;
template literals nested more than 8 deep, or more than 255 braces open inside one's `${`; a comment's opening or
end, a template literal's `${`, a style's `url(`, or the end tag of a script's code or of a style, that an action
splits, the text after the blocks and the fields that may follow read with it (`/{{ if b }}*`, `*{{ x }}/` in a
comment), or that a field's letters could finish (`</scr{{ x }}`, `u{{ x }}(`), an end tag whose name a run's end
cuts (`</script{{ x }}>`), a style's `(` after a field that another field or a block parts from it; `-->` at the
start of a handler's text after an action, and a character of a script's text that an action splits; a token of a
script that branches end differently and the text after them continues; a colon after a field at a URL's start and
other text or another field, which would make the scheme of both; a field in an `srcdoc`'s document outside its text
(in a tag, a comment, a raw-text element, or after what the reading does not follow: `svg`, `math`, `noscript`,
`plaintext`, `select`, a script's `<!--`, a tag a block cuts).

## Complexity

Linear in the length of the source and in the copies its templates are read into, one for each HTML context a call
enters a template in (at most 16 times its steps); n log n in its defines and in the contexts of its calls.

## Exceptions

- (1) None.
- (2) What copying a callable of `functions` throws.

## Notes

A template called at the start of an unquoted attribute value, `<a title={{ template "x" . }}>`, is refused ("a
template that ends in another HTML context than the one it is called in"): a deliberate difference from Go's
html/template, which accepts it and escapes what the template writes as an unquoted value (go1.27.1, with `x` writing
`a onmouseover=alert(1)`: `title=a&#32;onmouseover&#61;alert(1)`). A called template is read in the one context it is
called in and must end in it; at the start of a value that context is not settled yet — the next byte makes it a
quoted or an unquoted value — so no one reading of the template holds for every page it may stand in, and the stricter
answer is kept. After a byte of the value, `title=a{{ template "x" . }}`, or inside quotes, the call is read and
escaped for its place.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (auto s : {"<p title=\"{{ x }}\">", "{{ if b }}<a href=\"{{ end }}", "<script>{{ x }}"}) {
        auto t = txt::html_stencil::parse(s);
        if (t) {
            println("{}", t->render(txt::object{{"x", "\"&"}}));
        } else {
            println("line {}: {}", t.error().line(), t.error().message());
        }
    }
}
```

Output:

```text
<p title="&#34;&amp;">
line 1: branches end in different HTML contexts
line 1: the template ends inside a tag, an attribute, a script, a style or a comment
```

## See also

- [(constructor)](html_stencil.md)
- [render](render.md)
- [stencil_error](../stencil_error/README.md)
- [sgcl::txt::html_stencil](README.md)
