[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::tab_writer

```cpp
#include <sgcl/txt/tab_writer.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class tab_writer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::tab_writer` is [align_tabs](../align_tabs.md) streamed, Go's `tabwriter.Writer`: text is written to it
in pieces, held until its block of columns ends, and given back aligned. The module writes to no file, so the writer
gives its lines back rather than writing them; a program prints them or appends them where it wants. A cell is as
wide as a terminal shows it, where Go counts code points.

## Rules

- A handle of one word: a copy is the same writer, whose state it shares ([operator==](operator_cmp.md) says
  whether two are one). A writer is used by one thread at a time.
- A default-constructed writer is a working one, of the default [tab_options](../tab_options.md).
- A `tab_writer` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::tab_writer>` and `atomic_ref<txt::tab_writer>`, compared by identity.

## How it works

A writer keeps the text of the block of columns in hand and its cells (each its size and width, about 30 bytes, and
an index a line), so the memory it holds is that block's text. The text, the cells and the lines' starts are plain
memory the collector's trigger counts, so a writer let go of with a block in hand brings the cycle that frees it:
1000 writers of 100 lines let go of that way peak at 12.1 MB, where they peaked at 14.1 MB while the block was
managed memory, and 4000 of them at 14.2 MB. A block ends at a line without a tab, at a form feed, or at flush; its
lines are then aligned and written once into the string returned, of their size, as [align_tabs](../align_tabs.md)
writes them. Between the blocks the writer keeps its options and up to 64 KiB of room in each of the three, giving
back at the block's end what a larger block grew past that. A block's output is its widest cell's width on every line
of the block, as Go's.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](tab_writer.md) | constructs a writer with its options |

#### Modifiers

| Function | Description |
|---|---|
| [write](write.md) | takes text, gives back the lines whose columns it ended |
| [flush](flush.md) | gives back everything still held |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one writer |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::tab_writer w;
    for (int i : range(3)) {
        print("{}", w.write(txt::format("file_{}.txt\t{}\n", i, i * 1000 + 7)));
    }
    print("{}", w.flush());
}
```

Output:

```text
file_0.txt 7
file_1.txt 1007
file_2.txt 2007
```

## See also

- [align_tabs](../align_tabs.md)
- [tab_options](../tab_options.md)
- [sgcl::txt](../README.md)
