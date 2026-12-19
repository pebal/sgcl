[sgcl](../../README.md) › [txt](../README.md) › [html_document](README.md)

# sgcl::txt::html_document::parse

```cpp
static html_document parse(string_view text, const html_options& o = {});
```

Reads a document as a browser reads it: the WHATWG HTML parsing algorithm over UTF-8 text (a byte that is not UTF-8
read as U+FFFD, CR LF and CR as LF), the tokenizer and every insertion mode of the tree construction — the adoption
agency for misnested formatting, foster parenting for text in tables, templates, SVG and MathML. It never fails:
every error is recovered from, as the standard says, and reported only when the options ask.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the document |
| `o` | the [html_options](../html_options.md): the scripting flag, whether the errors are kept |

## Return value

The document.

## Complexity

Linear in the length of the text. The stack of open elements is indexed, so that no token walks it however deep the
document nests, and what the standard's algorithm does beyond the text has the bounds of the Notes.

## Exceptions

None that the program can cause; running out of memory ends it.

## Notes

Three bounds keep a hostile document linear; a document of practice never reaches them, and a browser has none of
them, so past them the tree may differ from a browser's:

- The list of active formatting elements keeps at most 64 entries after its last marker: the earliest is dropped,
  as the Noah's Ark clause drops the earliest of a kind. A hundred thousand distinct `<b x…>` are then not compared
  with one another.
- The elements the list makes again — reconstructed, or copied by the adoption agency — hold at most 16 bytes per
  byte of the text and 64 KiB, in all, each counted as what it holds: its node in the parser's arena and in the
  document (about 230 bytes) and each attribute twice; past it the text goes on without them. Thousands of open
  formatting elements are then not made again around every paragraph after them.
- The adoption agency moves at most 8 entries in the middle of the stack per byte of the text, at least 2^20, in
  all. A formatting element is then not moved up a hundred thousand nested blocks one at a time.

Past either of the last two, an adoption agency under way stops as at its count of eight, and a later one that would
copy or move elements handles its end tag as any other end tag; one with no special element above the formatting
element still closes it.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {

    auto mended = txt::html_document::parse("<p>a<b>b<i>c</p>d");
    println("{}", mended.body().inner_html());
}
```

Output:

```text
<p>a<b>b<i>c</i></b></p><b><i>d</i></b>
```

## See also

- [parse_fragment](parse_fragment.md)
- [to_string](to_string.md)
- [html_options](../html_options.md)
- [sgcl::txt::html_document](README.md)
