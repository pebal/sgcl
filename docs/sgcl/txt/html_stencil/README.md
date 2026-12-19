[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::html_stencil

```cpp
#include <sgcl/txt/html_stencil.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class html_stencil
    : public mixin::renderer<html_stencil> {
    public:
        using families = sgcl::families<family::renderer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::html_stencil` is a template whose page is HTML: [stencil](../stencil/README.md)'s syntax and values,
every field written escaped for the place in the page where it lands, as Go's html/template writes it. The
template's own text is read as HTML once, when the source is parsed, and each `{{ }}` is given the escaping of its
context. Go's html/template is the oracle of its tests.

## Rules

- A handle of one word to the parsed template, shared by copying. It takes part in the atomics by its word
  ([atomic](../../core/atomic-handle/README.md)), `atomic<txt::html_stencil>` and `atomic_ref<txt::html_stencil>`, compared by identity.
- The template is trusted, the data is not: a field cannot close an attribute or a string, open a tag
  or a script, or carry a scheme other than http, https or mailto into a URL. Only the template marks a value
  trusted, with `safe_html`, `safe_url`, `safe_attr`, `safe_js` or `safe_css` last in its pipeline (Go's typed
  strings); the data alone never can.
- The syntax, the values, the functions and the specifications are stencil's; the bare names of stencil and Go's
  dotted ones are read alike.
- Where it does not follow Go: an object in a script is written in the order its fields were set, where Go's JSON
  sorts the keys; a list or an object in an HTML context is written as stencil writes it, where Go writes its fmt
  form; entities in an attribute's text are decoded for the analysis as a browser decodes them there (every name,
  a numeric reference of any length, a legacy name without its semicolon kept as text before `=`, a letter or a
  digit), where Go decodes them as in text; a slash after a single `-` or after `<` in a script begins a regular
  expression (`a - /re/`), where Go reads a division; `-->` in a script is a comment only where nothing but spaces
  and comments stands before it on its line (`i-->0` is `i-- > 0`), where Go takes it anywhere; a `<script>`'s
  first `type` is the one read, after its entities are decoded, as the browser reads it, and the JSON of an
  `importmap` or a `speculationrules` script is read as a script, its fields written as JSON; a CSS value from
  data that begins with `*` is `ZgotmplZ`, since after the template's `/` it would open a comment, and so is one
  ending in `u`, `ur` or `url` that the template's text follows with `(`; a tag's name is read as the browser
  reads it, to a space, `/` or `>`
  (`<title=>` is no title, `<script.x>` no script), so a template whose tag names Go finds ambiguous
  (`<a=-->`, `<onclick=</p>`) and refuses is read and written, its fields in the text they stand in.
- A string's text of a script or a style that ends in a backslash before a field or an action is refused, as Go
  refuses it: the backslash would escape what follows.
- It refuses more than Go, where data could change what the analysis read:
  - a field or the template's text that continues an attribute's name begun before it, unless that name already is
    an event handler, a URL, a style or a srcset (`on{{ ev }}` keeps a handler's escaping, as in Go; `hr{{ x }}`
    could become `href`), or the field is piped through `safe_attr`; a field, but not text, may also finish a
    `data-` or an `aria-` name ending with `-`, in any case (`data-{{ k }}` stays a plain name, `data-{{ k }}-x` is
    refused), and no other: after `http-`, `accept-`, `hx-`, `x-`, `v-` or any other prefix ending with `-` data
    could write `http-equiv`, `accept-charset` or a name a script framework reads as code (`hx-on`, `x-init`,
    `v-html`); a URL name that could still become `srcdoc` or `srcset` (`src{{ k }}`, `srcs{{ k }}`) is refused
    although it is a URL;
  - a character reference at the end of an attribute's text that what follows it (a field, or text after a block)
    could finish, in a script, a style, a srcset, an `srcdoc` or a URL whose scheme the text before it has not
    settled (`href="&{{ x }}"`);
  - template literals nested more than 8 deep, or more than 255 braces open inside one's `${`;
  - a comment's opening or end, a template literal's `${`, a style's `url(`, or the end tag of a script's code or of
    a style, that an action splits (`/{{/* */}}*`, `<!{{/* */}}--`, `</scr{{/* */}}ipt>`): the text the blocks after
    it may lead to is read with it (`/{{ if b }}*`), and so is the text after a field that may write nothing
    (`*{{ x }}/` in a comment); a field after such an opening begun that its letters could finish is refused
    (`</scr{{ x }}`, `u{{ x }}(`), and so is an end tag whose name a run's end cuts (`</script{{ x }}>`) and a
    style's `(` after a field that another field or a block parts from it. In a script's string, template literal or
    pattern the `<` of `</script`, `<!--` or `<script` is written `\x3C`, as Go writes it, and so is a `<` that
    begins one which the run's end cuts (`"<{{ x }}"`, where the data could write `!--`);
  - `-->` at the start of a handler's text after an action, whose line the text before it may have begun
    (`i{{/* */}}-->x` is `i-- > x`), and a character of a script's text that an action splits;
  - a tag's name that is `script`, `style`, `title` or `textarea`, continued by a field (`<script{{ x }}>`, no
    script), or that is or could still become one, continued by the template's text after an action
    (`<scr{{/* */}}ipt>`); any other name a field may finish with digits only (`<h{{ level }}>`), its letters
    written `ZgotmplZ` (`<b{{ x }}>` with `x = ase` would be a `base`, which Go writes);
  - a slash after `yield` or `await`, which is a pattern in a generator or an async function and a division where
    they are names;
  - a token of a script that branches end differently and the text after them continues
    (`{{ if b }}a{{ else }}b{{ end }}c`); a token an action merely splits is read whole (`ret{{/* */}}urn`);
  - a colon of the template's text after a field at a URL's start and other text or another field
    (`{{ s }}x:`, `{{ a }}{{ b }}:`), which would make the scheme of both.
- A field at a URL's start that the template's text follows with a colon at once (`{{ s }}://{{ h }}`) is the
  whole scheme: `http`, `https` or `mailto` in any case, `#ZgotmplZ` otherwise. While a field at a URL's start may
  still be writing the scheme (no `/`, `?` or `#` after it yet), a field after the text is filtered as one at the
  start. Spaces and controls before a URL are not its start.
- A field in an `srcdoc` value is text of the iframe's document, escaped twice (as HTML text, then as the attribute's
  value), so markup in the data stays text; Go escapes it once, as a plain attribute. The document is read after
  the value's entities are decoded, as the browser's tokenizer reads it, and a field is refused in its tags, its
  comments and its raw-text elements (`script`, `style`, `xmp`, `iframe`, `noembed`, `noframes`) — in `textarea`
  and `title` it is text — and after what the reading does not follow: `svg` and `math` (foreign content),
  `noscript`, `plaintext`, `select`, a script's `<!--`, a tag or an end tag that a block cuts. Trusted HTML in an
  `srcdoc` is the document's own markup and is trusted to leave it in its text, but in its `title` or `textarea`
  it is text too (its `</title>` would end the element). A value is read as a document
  wherever the attribute is named `srcdoc`, on any element.
- An attribute's name from data is letters and digits of no special kind, and none of the names whose value Go
  calls unsafe (`type`, `value`, `content`, `rel`, `method`, `form`, …): those are `ZgotmplZ`.
- A template read from outside the program is rendered within [stencil_options](../stencil_options.md): its words
  can ask for far more page than they are long.
- A value of read-only state: any number of threads render one template.

### Templates that call one another, and the nonce

A source may hold `{{ define }}`, `{{ template }}` and `{{ block }}` as a [stencil](../stencil/README.md)'s does, and
a template called from a place in the page is read in that place: a partial called in text and in an attribute's
value is two copies, each escaping its fields for its place, all settled when the source is read, as Go's
`html/template` reads a template called from a context. A called template must end in the context it began in; after
a call in a script, a slash is ambiguous, as after branches that end differently. The calls of a render are bounded
as a stencil's, in how deep they go and in the blocks they hold open
([stencil_options](../stencil_options.md#how-it-works)). Files that call one another are an
[html_stencil_set](../html_stencil_set/README.md).

A render may write a Content Security Policy nonce into the template's own `<script>` and `<style>` tags
([html_render_options](../html_render_options.md)): their places are found when the source is read, and the render
writes the nonce there and looks at nothing else.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](html_stencil.md) | constructs the empty template, or the one a literal spells |
| [parse](parse.md) | reads a template from outside the program (static) |

#### Rendering

| Function | Description |
|---|---|
| [render](render.md) | the page of the values, unbounded or within stencil_options |
| [render_to](render_to.md) | the page into memory the caller lends, unbounded or within stencil_options |

#### Observers

| Function | Description |
|---|---|
| [source](source.md) | the text it was read from |

#### From txt::mixin::renderer

The question whose answer is the same in every template ([mixin::renderer](../mixin/renderer/README.md)).

| Function | Description |
|---|---|
| [parses](../mixin/renderer/parses.md) | checks whether a source is one, with nothing kept (static) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page(R"(<ul>{{ range items }}
<li><a href="/search?q={{ . }}" title="{{ . }}">{{ . }}</a></li>{{ end }}
</ul><script>var n = {{ count }};</script>)");
    println("{}",
            page.render(txt::object{{"items", txt::list{"a&b", "<i>", "x y"}}, {"count", 3}}));
}
```

Output:

```text
<ul>
<li><a href="/search?q=a%26b" title="a&amp;b">a&amp;b</a></li>
<li><a href="/search?q=%3ci%3e" title="&lt;i&gt;">&lt;i&gt;</a></li>
<li><a href="/search?q=x%20y" title="x y">x y</a></li>
</ul><script>var n =  3 ;</script>
```

## See also

- [stencil](../stencil/README.md)
- [stencil_error](../stencil_error/README.md)
- [stencil_options](../stencil_options.md)
- [Benchmarks](../benchmarks.md)
- [sgcl::txt](../README.md)
- [family::renderer](../family/renderer.md),
  [mixin::renderer](../mixin/renderer/README.md): the family it declares and its provider
