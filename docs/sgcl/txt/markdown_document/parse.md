[sgcl](../../README.md) › [txt](../README.md) › [markdown_document](README.md)

# sgcl::txt::markdown_document::parse

```cpp
static markdown_document parse(string_view text, const markdown_options& o = {});
```

Reads a Markdown text into a tree of immutable [markdown_node](../markdown_node/README.md)s, as
[markdown_to_html](../markdown_to_html.md) reads it, and keeps the options for [to_html](to_html.md). Never fails.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the Markdown |
| `o` | the [markdown_options](../markdown_options.md) |

## Return value

The document.

## Complexity

Linear in the length of the text, with the limits of the Notes; a blank line inside nested lists costs a step for
each list item open around it, as in cmark. A code span's closer is found in linear time: a backtick run with a
closer is scanned to it, which is its content, read once; the first opening run of a block that has none makes the
parser read the rest of the block's backtick runs once — lengths up to k, where k(k+1)/2 is at most the bytes left, in
a table of k+1 positions, longer ones as sorted pairs of length and position — and every later run without a closer
is answered from them by one lookup. At worst O(r log r) in the r backtick runs of a block, and linear in its
bytes, whatever the lengths of its runs.

## Exceptions

None.

## Notes

Two limits of cmark and cmark-gfm keep a hostile text linear; a text of practice never reaches them:

- The references copy their destinations and titles into the links that use them up to the length of the text, at
  least 100 000 bytes, in all; past it a reference is not found and its text stays text. `[x]` a hundred thousand
  times over a destination of a megabyte then makes no 100 GB.
- The rows of the tables are padded with empty cells up to an eighth of the length of the text and 2048 cells, in
  all; past it the table ends and the row starts a paragraph. A header of thousands of columns over lines of one
  character then makes no columns × lines cells: a padded cell costs about 300 bytes with its node in the document,
  so the cells stay within about 40 bytes a byte of the text and 600 KB (cmark-gfm allows the length of the text, at
  least 524 288 cells).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {

    auto root = txt::markdown_document::parse("Hello *world*.\n").root();
    println("{} {}", root.size(), root[0].size());
}
```

Output:

```text
1 3
```

## See also

- [root](root.md)
- [markdown_to_html](../markdown_to_html.md)
- [sgcl::txt::markdown_document](README.md)
