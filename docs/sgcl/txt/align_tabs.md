[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::align_tabs

```cpp
#include <sgcl/txt/tab_writer.h>   // or <sgcl/txt.h>

string align_tabs(string_view text, const tab_options& o = {});
```

Returns the text with its cells aligned in columns, as Go's `text/tabwriter` aligns them (elastic tabstops). Cells
end at a tab (`\t`) or a soft tab (`\v`), lines at a line feed (`\n`) or a form feed (`\f`). The tab-ended cells at
one place of consecutive lines are a column, as wide as its widest cell and the padding; the last cell of a line,
ended by its line break, is in no column. A line without a tab ends the columns above it, and a form feed ends every
column (it is written as a line feed). Text between two 0xFF bytes is one piece of a cell, its tabs and line breaks
included. A cell is as wide as a terminal shows it — an East Asian wide character two columns, a combining mark none
— where Go counts code points; for text of one column a character the output is Go's.

## How it works

The text is read once into its cells: each cell's bytes stay in one buffer of the text (a copy of it), and a cell is
its size and width beside them, about 30 bytes, and an index a line. When a block of columns ends (a line without a
tab, a form feed, the end) the block's widths are worked out, the size of its lines counted, and the lines written
once into a string of that size: what a call holds beyond the text and its cells is the output itself, never a
growing copy of it. The output is as wide as each column's widest cell, on every line of the block, as Go's: one cell
of ten thousand characters over ten thousand lines that keep its column is a hundred megabytes of padding, which is
what was asked for; a program that aligns text from outside bounds the width of its cells first.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the cells, their tabs and line breaks |
| `o` | the [tab_options](tab_options.md): widths, padding, alignment, HTML, escapes |

## Return value

The aligned text.

## Complexity

Linear in the length of the text and of the output. The output is a column's widest cell and the padding on every
line of its block, so it may be the text's length squared (see How it works).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    print("{}", txt::align_tabs("name\tsize\tkind\nmain.cpp\t1204\tsource\nREADME\t88\ttext\n"));
    print("{}", txt::align_tabs("名前\tサイズ\nファイル\t12\n", {.padding = 2}));
    print("{}", txt::align_tabs("a\tbb\tc\nddd\te\tf\n", {.pad_char = '.', .align_right = true}));
}
```

Output:

```text
name     size kind
main.cpp 1204 source
README   88   text
名前      サイズ
ファイル  12
...a.bbc
.ddd..ef
```

## See also

- [tab_writer](tab_writer/README.md)
- [tab_options](tab_options.md)
- [columns](columns.md)
- [sgcl::txt](README.md)
