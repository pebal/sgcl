[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::minify_css

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    string minify_css(string_view css, const css_minify_options& options = {});
}
```

The same sheet in fewer bytes, never another meaning: comments and the white space the grammar does not need taken
out, and the last `;` of a block. In declarations' values — never in a custom property's (`--x`), whose value is not
CSS until it is used, never in `@property`'s descriptors, never inside a function (`calc()`, `var()`, `url()` …) — a
zero length loses its unit (`0px` → `0`) in a property of lengths only (margins, padding, insets, sizes, border
widths and radii, gaps, spacing, `font-size`, shadows, background position and size: not `z-index`'s or `opacity`'s,
where `0px` is invalid, nor `flex`'s or `line-height`'s, where `0` is a factor), a percentage only in margins and
padding (a size's or an inset's `0%` of an indefinite size behaves as `auto`), a number its leading zero (`0.5` →
`.5`), and a colour takes its shortest spelling (`#AABBCC` → `#abc`, `#ff0000` → `red`, and in a property that holds
only a colour, `white` → `#fff`). Rules are never merged or reordered, and no token changes but by these: a sheet
reads the same rules after as before. A comment beginning `/*!` (a licence) between the top-level rules is kept
once, before the rules (after a first `@charset` without a block, which stays first); one inside a rule goes as any
comment does, but in a custom property's value, which is written as it is. A sheet declares its encoding only by its
first bytes, `@charset "`, a name without `"` and `";`, the name read without the ASCII white space at its ends and
without regard to ASCII case (`UTF-8` is `utf-8`). A first `@charset` is written first, `@charset` and one space
before its prelude, which can make those bytes where the source's were another form (`@charset "…" ;`, one after a
comment), or give them another name (a comment inside the source's name dropped: `"iso-8859-2` LF `/**/";` names no
encoding, `"iso-8859-2` LF `";` names ISO-8859-2); there the minified sheet gets a second space after the keyword,
`@charset  "…`, so it never declares an encoding the source did not declare by the same name. One with a block is
written as any other at-rule, and the same check holds for it. Go has no CSS in its standard library; `esbuild
--minify` and `lightningcss` do more (merging rules), which this does not.

## How it works

The sheet is read ([css_stylesheet::parse](css_stylesheet/parse.md)) and written back rule by rule: each prelude's
and value's tokens joined with a space only where the place needs one — between two tokens that would otherwise run
together (each pair checked by tokenizing it), around `+` and `-` (calc's), between the compounds of a selector
(a combinator) — and a comment kept as `/**/` where it alone parted two tokens, or where a rewritten token would run
into its neighbour that the source's did not (`0px.5px` → `0/**/.5px`, `#f00(` → `red/**/(`). A name ending in a
hex escape that the source ended with a comment gets two spaces where white space follows it, the first the
escape's own (`\e/**/ x` → `\e  x`, not the one name `\e x`).

Nor does a join make `<!--`, `-->` or `</style` (in any case) across two tokens: `</style` ends a `<style>` element
of HTML, `<!--` and `-->` are HTML's comment markers, and `<!--` is also a token of CSS (CDO), which `<`, `!` and
`--` written together become. Such a join is parted by a space where the source had white space inside the sequence
(`< !--` stays `< !--`, `a-- > b` is `a-- >b`), else by `/**/`; at each join the last 6 bytes written are compared,
and nothing is allocated. What this does not catch: a sequence inside one token of the source — a string
(`"</style>"`), a url, a licence comment kept, a CDO or CDC token inside a value — stays as the source had it, and
so does one across the tokens of a custom property's value, which is written as it is (`--c:a-->` keeps its `-->`,
where `b:a-->` is written `b:a--/**/>`); so a program that puts a sheet from outside into a `<style>` escapes it
itself, as [inline_css](inline_css.md) does (it writes `</` as `<\/`).

Numbers are read whatever the C locale's decimal mark. The time is linear in the sheet, and the memory is the parsed
sheet and the text. The text is written once, straight into the string returned: no `std::string` between, and no copy
at the end but for a text that fills less than half of its room, which goes into a string of its exact size; a sheet
whose `@charset` needs the second space is written once more, into a string taken at its exact size with that space, the
only place the text is written twice. Its room doubles as it grows, each doubling copying what was written so far into
the new room (fewer than 2n characters copied in all), the rooms of a text of n characters adding up to less than 4n,
and the string returned keeps at most as much room again as its length; the parse, not the writing, is most of a call's
memory.

## Parameters

| Parameter | Description |
|---|---|
| `css` | the sheet |
| `options` | whether licence comments are kept |

## Return value

The minified sheet. Run twice, the same.

## Complexity

Linear in the sheet.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::minify_css("/* menu */\n.menu > a , .menu b {\n  color : #FF0000 ;\n"
                                  "  margin: 0px 0.5em ;\n  width: calc(100% - 0px);\n}\n"));
    return 0;
}
```

Output:

```text
.menu>a,.menu b{color:red;margin:0 .5em;width:calc(100% - 0px)}
```

Where taking out the white space would join tokens into `<!--` or `-->`, a space stays:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{}", txt::minify_css("a { b: < !-- }\nx-- > y { c: d }"));
    return 0;
}
```

Output:

```text
a{b:< !--}x-- >y{c:d}
```

## See also

- [css_minify_options](css_minify_options.md)
- [css_stylesheet](css_stylesheet/README.md)
