[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::markdown_to_html

```cpp
#include <sgcl/txt/markdown.h>   // or <sgcl/txt.h>

string markdown_to_html(string_view text, const markdown_options& o = {});
```

Returns the HTML of a Markdown text: CommonMark 0.31.2 — every block and inline rule of the specification, link
reference definitions, entities, the delimiter rules of emphasis — and GitHub's extensions: tables, strikethrough,
extended autolinks (`www.`, `http://`, `https://`, e-mail addresses, `mailto:` and `xmpp:`), task list items. The HTML
is cmark's, byte for byte in its form: `<br />`, `<hr />`, a code block's language as `class="language-…"`, a tight
list's paragraphs without `<p>`. Safe by default: raw HTML is left out (a comment, `<!-- raw HTML omitted -->`, in its
place) and the destination of a link or an image to `javascript:`, `vbscript:`, `file:` or `data:` (but images of PNG,
GIF, JPEG and WebP) is emptied. Never fails: every text is a document.

## How it works

The text is written once, straight into the string returned: no `std::string` between, and no copy at the end but for a
text that fills less than half of its room, which goes into a string of its exact size. Its room doubles as it grows,
each doubling copying what was written so far into the new room (fewer than 2n characters copied in all), the rooms of a
text of n characters adding up to less than 4n, and the string returned keeps at most as much room again as its length.
The parse comes first and holds the tree, which dominates the memory of a call.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the Markdown, UTF-8 (a byte that is not UTF-8 passes through; NUL becomes U+FFFD) |
| `o` | the [markdown_options](markdown_options.md): the extensions, raw HTML, line breaks, URLs |

## Return value

The HTML.

## Complexity

Linear in the length of the text, with the limits of the Notes; a blank line inside nested lists costs a step for
each list item open around it, as in cmark. A code span's closer is found in linear time: a backtick run with a
closer is scanned to it, which is its content, read once; the first opening run of a block that has none makes the
parser read the rest of the block's backtick runs once — lengths up to k, where k(k+1)/2 is at most the bytes left, in
a table of k+1 positions, longer ones as sorted pairs of length and position — and every later run without a closer
is answered from them by one lookup. At worst O(r log r) in the r backtick runs of a block, and linear in its
bytes, whatever the lengths of its runs. An extended autolink's end is found in one pass back over its tail, its
parentheses counted once, a domain is read once however many `www.` stand inside it after a `_`, and a line of many
autolinks is read once, the plain text between two of them never scanned again for the next one. A paragraph's line
under which a delimiter row may start a table is read as that table's header once, and every line as a delimiter row
once at most: none after a delimiter row of the paragraph has met a header of another count.

## Exceptions

None.

## Notes

Two limits after cmark and cmark-gfm keep a hostile text linear; a text of practice does not reach them (a table
row that writes its own cells takes none of the padding):

- The references copy their destinations and titles into the links that use them up to the length of the text, at
  least 100 000 bytes, in all; past it a reference is not found and its text stays text. `[x]` a hundred thousand
  times over a destination of a megabyte then makes no 100 GB.
- The rows of the tables are padded with empty cells up to an eighth of the length of the text and 2048 cells, in
  all; past it the table ends and the row starts a paragraph. A header of thousands of columns over lines of one
  character then makes no columns × lines cells: a padded cell costs about 300 bytes with its node in a document,
  so the cells stay within about 40 bytes a byte of the text and 600 KB (cmark-gfm allows the length of the text, at
  least 524 288 cells).

An extended autolink (GFM 0.29, section 6.9) follows the section's text where it is clear, and GitHub's own
implementation, cmark-gfm 0.29.0.gfm.14, where the text reads two ways or is silent; where the library wrote before what
one of the two writes, it keeps it. A `www.` (in lower case, as the section writes it) or URL one (`http://`, `https://`
and `ftp://`, the scheme in any case) starts at a line's start, after white space or after `*`, `_`, `~` or `(`. It is
read from the text as written: an escape is a backslash and its character, an entity reference its characters, and
emphasis, a code span or a link inside it are characters (`www.x.org/*a*` links `www.x.org/*a`); none starts while a `[`
before it is still open, so a link's text keeps its `]`. Its domain is segments of ASCII letters and digits, `-`, `_`
and every byte above 0x7F between periods, none empty, read as far as such characters go, at least one period (but for
a URL's), no `_` in the last two segments; an escaped `\_` there counts as the `_` it stands for, as cmark-gfm reads it
(`www.x.org\_a` and `www.x\_y.org` are no links, `www.x\_y.z.org` is linked as written), and every other escape ends
the domain. It runs to white space or `<`, and then its end is left out, one character after another:

- a trailing `?`, `!`, `.`, `,`, `:`, `*`, `_`, `~`, `'` or `"`: `https://a.b/c'.` links `https://a.b/c`, and
  `http://a.b/c"x` keeps its `"`;
- a trailing `;` with the `&` and the letters and digits before it, an entity reference: `www.x.org&amp;` links
  `www.x.org`; a `;` after anything else stays, and ends the link: `www.x.org/a;` and `www.x.org&#38;` are linked whole;
- a trailing `)` while the link holds more `)` than `(`: `www.x.org/a)b)c)` links `www.x.org/a)b)c`.

An e-mail address starts wherever its local part does, the section saying both that every extended autolink starts where
a `www.` one may and that an address is "recognised within any text node", which cmark-gfm reads (`x/a@b.cd` links
`a@b.cd`); it ends at its domain, a trailing `.` left out, and one right before another `@` is none (`a@b.cd@e.f` links
`b.cd@e.f`). `mailto:` or `xmpp:` where no letter or digit stands before it makes the link of the address after it, the
protocol held in it (`mailto:me@example.com`); `xmpp:` takes a resource too, a `/` and letters, digits, `@` and `.` up
to the next `/`, its trailing `.` left out.

Where the section and cmark-gfm part, the library writes as one of them does, and the other's answer is named here. As
cmark-gfm, not the section: `ftp://`, which the section's list of schemes does not hold; a URL's domain without a period
(`http://a`), unless it starts with `-`, which neither links; and a trailing `'` or `"` left out, which its list of
trailing punctuation does not hold. As the section, not cmark-gfm: a URL autolink starts only where every extended
autolink may (cmark-gfm links one after any character but a letter: `#https://a.b/c`, `1https://a.b/c`); `http://-.a` is
linked (cmark-gfm links no domain that starts with `-`), and `http://a_` is not (cmark-gfm links `http://a`); a `;`
after no entity's `&` and letters and digits stays (cmark-gfm leaves out every trailing `;`: `www.x.org/a` of
`www.x.org/a;`, `www.x.org&#38` of `www.x.org&#38;`); `xmpp:foo@bar.baz/txt/bin` links `xmpp:foo@bar.baz/txt` (cmark-gfm
the whole) and `xmpp:foo@bar.baz/txt@bin.com` the whole (cmark-gfm `txt@bin.com` alone); `mailto:@b.cd` is no link, an
address needing a character before its `@`; `mailto:mailto:a@b.cd` links the second `mailto:a@b.cd`, a local part
holding no `:`; `xmpp:a@b.cd/r-s` links `xmpp:a@b.cd/r`, and `xmpp:a@b.cd/` links `xmpp:a@b.cd` (cmark-gfm takes the
whole first, and makes no link of the second); `www..x` is no link, a segment being never empty; `www.x.org_` and `www.x.org\_`
are none, the domain's last segment holding its `_` (cmark-gfm links `www.x.org` and `www.x.org\` where nothing follows
the `_`, and nowhere else); `a@b.cd@x` is none, `x` holding no period (cmark-gfm links `b.cd@x`); an e-mail address whose
domain ends in a digit is linked, the section asking of its last character only that it be no `-` or `_` (`a@b.cd1`,
`x/a@b.cd1`, `mailto:a@b.cd1`: cmark-gfm links none).

A task list item's marker (GFM 0.29, section 5.3) needs white space after it, a space, a tab, or a line end with more
of the item's paragraph after it: `- [ ]` alone is the text `[ ]`, and a marker that ends its item writes no paragraph
after it, as cmark-gfm writes both. A table's header line may follow a paragraph's line (section 4.10 is silent;
cmark-gfm and GitHub's renderer start the table there): `foo`, `a|b`, `-|-` writes the paragraph `foo` and the table.
As cmark-gfm writes them, a line that starts a list item with `-` and white space starts it even where it reads as a
delimiter row too (`a|b`, `- | -` writes the paragraph and the item `| -`), and no table starts after a delimiter row
whose header line has another number of cells: `foo`, `-|-`, `bar|baz`, `-|-` is one paragraph. There a header line
of a pipe alone holds no cell, white space before it a space or a tab and after it a vertical tab or a form
feed too, as cmark-gfm reads it (`a`, `|`, `|-` is one paragraph); as a paragraph's only line it is a header of one
empty cell (`|`, `|-`, as md4c writes it; cmark-gfm writes the paragraph). Where cmark-gfm parts
from the specification, the specification is kept: a task item inside a block quote, one that opens a list on its
parent item's line (`- - [ ] a`) and one whose marker ends its line before the item's text are tasks (cmark-gfm writes
their markers as text); a paragraph's continuation lines lose their leading white space (CommonMark 4.8; cmark-gfm
keeps it on a lazy line); a link reference definition before a table's header is one (cmark-gfm writes it as a
paragraph's text); a list item holding a paragraph and then a table without body rows leaves its list tight, no blank
line standing between its blocks (CommonMark 5.3; cmark-gfm makes the list loose).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    print("{}", txt::markdown_to_html(
                    "# Title\n\nSome *emphasis* and **strong** text.\n\n- one\n- [x] two\n"));
    print("{}", txt::markdown_to_html("<b>raw</b> [x](javascript:alert(1))\n"));
    print("{}", txt::markdown_to_html("<b>raw</b>\n", {.raw_html = true}));
}
```

Output:

```text
<h1>Title</h1>
<p>Some <em>emphasis</em> and <strong>strong</strong> text.</p>
<ul>
<li>one</li>
<li><input type="checkbox" checked="" disabled="" /> two</li>
</ul>
<p><!-- raw HTML omitted -->raw<!-- raw HTML omitted --> <a href="">x</a></p>
<p><b>raw</b></p>
```

## See also

- [markdown_document](markdown_document/README.md)
- [markdown_options](markdown_options.md)
- [sanitize_html](sanitize_html.md)
- [sgcl::txt](README.md)
