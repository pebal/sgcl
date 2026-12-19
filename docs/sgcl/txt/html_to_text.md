[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::html_to_text

```cpp
#include <sgcl/txt/html_text.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    string html_to_text(string_view html, const html_text_options& options = {});            // (1)
    string html_to_text(const html_document& doc, const html_text_options& options = {});    // (2)
}
```

1. A page of HTML as plain text, as the text part of a mail, a preview or a log line needs it: the page read by
   [html_document::parse](html_document/parse.md), then written a block at a time.
2. The same of a parsed document.

- (1–2) Block elements are paragraphs parted by one empty line, wrapped at `width` columns
  ([wrap](wrap.md): UAX #14's breaks, a grapheme's East Asian width); `h1` is underlined with `=` and `h2` with `-`
  (Markdown's setext), `h3` to `h6` follow `###` to `######`; a `ul`'s items follow `* `, an `ol`'s their numbers
  (`start`, `reversed` and an item's `value` honoured, read as HTML reads them: an integer of the 32-bit range, or
  ignored), a list in an item indented under it; a `blockquote` follows
  `> `; `pre` is kept as it is and never wrapped; `br` is a line break and `hr` `----`; a table's cells are aligned in
  columns ([align_tabs](align_tabs.md)), a cell's text on one line; `head`, `script`, `style`, `template`,
  `noscript`, `select`, and an element with the `hidden` attribute or `aria-hidden="true"` are left out; white space is
  collapsed as CSS's `white-space: normal` collapses it, entities decoded by the parser. A link is written as
  [link_style](link_style.md) says, an image as its `alt` in brackets. The text is valid UTF-8 and ends with one line
  feed; a page with no text is `"\n"`.

## How it works

One walk of the parsed tree without recursion (a stack of the open elements), writing each paragraph's text as it
comes and wrapping it where it ends; a list item, a quote and a definition add a prefix to the lines inside them
(a term none: its text is not indented), so the prefixes a line goes over are what it writes.
A table's rows are gathered, then aligned: a table wider than 256 columns, with a cell longer than 4 KiB, or whose
aligned lines would pass the room `max_output` leaves, is written a row a line, its cells parted by two spaces —
aligning pads every cell of a column to the widest, which a few wide cells over many rows would multiply. The walk
stops once the text passes `max_output`, which then is cut at a grapheme and ends with `…`. The cost is linear in the
page; the memory the parsed tree and the text.

The text is written once, straight into the string returned: no `std::string` between, and no copy at the end but for a
text that fills less than half of its room, which goes into a string of its exact size. Its room doubles as it grows
(each doubling copying what was written so far, fewer than 2n characters in all) and is never taken past `max_output`
and 4 KiB: once a doubling would pass half of that, the room is taken at that size at once, so a text cut at
`max_output` holds about `max_output` of room, not twice it, and is cut in that room. All of it is managed memory,
nothing of the text in plain memory: a call cut at 1 MiB grows the process by about 2.6 MB.

## Parameters

| Parameter | Description |
|---|---|
| `html` | (1) the page |
| `doc` | (2) the parsed page |
| `options` | the width, the links, the images, the most bytes |

## Return value

The text.

## Complexity

Linear in the page and the text written.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string page = "<h1>Notice</h1><p>Read the <a href='https://example.org/terms'>terms</a> "
                  "before you <b>sign</b>.</p><ul><li>one</li><li>two</li></ul>";
    print("{}", txt::html_to_text(page));
    return 0;
}
```

Output:

```text
Notice
======

Read the terms [1] before you sign.

* one
* two

[1] https://example.org/terms
```

A narrow width, a table and a quote:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string page = "<blockquote>Words that wrap at twenty columns.</blockquote>"
                  "<table><tr><th>Name</th><th>Qty</th></tr><tr><td>kiwi</td><td>12</td></tr></table>";
    print("{}", txt::html_to_text(page, {.width = 20}));
    return 0;
}
```

Output:

```text
> Words that wrap at
> twenty columns.

Name  Qty
kiwi  12
```

## See also

- [html_text_options](html_text_options.md), [link_style](link_style.md)
- [html_document](html_document/README.md): the parser
- [wrap](wrap.md), [align_tabs](align_tabs.md)
- [markdown_to_html](markdown_to_html.md): the other way
