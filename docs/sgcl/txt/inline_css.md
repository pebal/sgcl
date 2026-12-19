[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::inline_css

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    string inline_css(string_view html, string_view css = {},
                      const css_inline_options& options = {});
}
```

The page with a stylesheet's declarations written into the `style` attribute of every element its rules match, as
mail programs that drop `<style>` need it (Premailer and Juice do this for mail). The cascade is CSS Cascade 4's for
one origin: an `!important` declaration over one that is not, then the more specific selector, then the later in the
sheet; an element's own `style` attribute over the sheet but for the sheet's `!important` (and its own `!important`
over that), read as a list of declarations (a declaration holding a `}` of its own is invalid and left out). With `css` empty, the page's own `<style>` elements (of no type or `text/css`) are inlined and taken out;
with a sheet given, the page's are kept as they are; a `<style>` whose `media` is other than empty, `all` or `screen`
is left as it is. What a style attribute cannot hold — rules inside `@media` and other at-rules, selectors with a
pseudo-class a user or a browser decides (`:hover`, `:focus`, `:visited`, `:link`, `:invalid`, `:checked`'s
`:indeterminate`, `:placeholder-shown` and the like, also inside `:not()`) or a pseudo-element, rules with nested
rules — is kept in a `<style>` at the end of the head ([css_inline_options](css_inline_options.md)), else dropped.
That `<style>` is raw text to an HTML parser, ended by the first `</style`: each `</` of the sheet is written `<\/`,
which CSS reads as `</` in a string, a `url()` or a comment, so a sheet cannot close the element and open a script.

## How it works

The page is parsed ([html_document](html_document/README.md)) and the sheet read
([css_stylesheet](css_stylesheet/README.md)) whole, without the token limit of
[css_parse_options](css_parse_options.md), which is meant for sheets from outside: the page and its sheets are the
program's, and a rule the parse left unread would be neither inlined nor kept. The memory of that parse is linear in the
sheet. The one bound left on it is a sheet of 4 GiB or more, whose offsets a token cannot hold: no rule of it is read,
and the sheet stays as it was written in the `<style>` of what is not inlined (dropped with it where
`keep_style_elements` is false). Each selector of each style rule is matched against the document once
([css_selector::select](css_selector/select.md)) and its specificity taken ([specificity](css_selector/specificity.md)).
The declarations each element is given are put in order of their precedence, the winner of each property kept, and
written as its style attribute in that order, so a shorthand of less precedence comes before a longhand of more. The
page is written back by the HTML serialization algorithm with those attributes: the nodes are never changed. Bounded by
the input (the page's and the sheet's bytes): the matching's work — each element visited and its attributes, each step
of a combinator's or `:has`'s walk, the attribute bytes read — at most 2^20 and 64 a byte, checked after each element;
the declarations given to the elements — 40 bytes each and their text — at most 1 MiB and 32 bytes a byte; and 10 000
rules. Past any of them the rest of the rules stay in the `<style>` (so they no longer win over what was inlined, a
style attribute being above any selector). The match goes a call deeper for each compound a combinator reaches and for
each selector nested in a pseudo-class, and looks first at the stack the thread has left: where it is under the
library's reserve (32 KB in an optimized build, 64 KB in one with assertions, 256 KB under a sanitizer), the match is
cut and the rules from that selector on stay in the `<style>` as past the bounds above; nothing runs off the end of the
stack. How deep a small stack holds depends on the build: a compound takes about 190 bytes of the stack optimized and
about 540 without optimisation, a nesting of `:is` of eight compounds about 1.5 and 5.7 KB.

The page is written once, straight into the string returned: no `std::string` between, and no copy at the end but for a
text that fills less than half of its room, which goes into a string of its exact size. Its room doubles as it grows,
each doubling copying what was written so far into the new room (fewer than 2n characters copied in all), the rooms of a
text of n characters adding up to less than 4n, and the string returned keeps at most as much room again as its length.
A page with no head to hold the rules that stay (a fragment) has them at its start: the page and those rules are joined
once into a string taken at their exact size. The parse of the page and the sheet, not the writing, is most of a call's
memory.

## Parameters

| Parameter | Description |
|---|---|
| `html` | the page |
| `css` | the sheet; empty: the page's own `<style>` elements |
| `options` | what becomes of what cannot be inlined, and of the classes |

## Return value

The page.

## Complexity

Linear in the page and the sheet: at most 64 steps of matching and 32 bytes of declarations given for each of their
bytes (and 2^20 of each), the output at most that and the page.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string page = "<html><head><style>p { color: gray } .note { color: red; margin: 0 } "
                  "a:hover { color: blue }</style></head>"
                  "<body><p class=note style=\"margin: 1em\">Hi <a href=x>there</a></p></body></html>";
    println("{}", txt::inline_css(page));
    return 0;
}
```

Output:

```text
<html><head><style>a:hover{color:blue;}</style></head><body><p class="note" style="color: red; margin: 1em;">Hi <a href="x">there</a></p></body></html>
```

## See also

- [css_inline_options](css_inline_options.md)
- [css_stylesheet](css_stylesheet/README.md), [css_selector](css_selector/README.md)
- [html_to_text](html_to_text.md): the text part of the same mail
