[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::columns

```cpp
int columns() const noexcept;
```

Returns the width the next line is drawn in, as the drawing takes it: the columns given to the
[constructor](line_editor.md) or by [set_columns](set_columns.md), and never fewer than 2. On the program's own
terminal it is the terminal's width at the last read, 80 before the first. The copies of an editor are the same
editor, so a copy's `set_columns` shows here.

## Parameters

None.

## Return value

The width, at least 2.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys;
    io::buffer screen;
    io::line_editor ed(keys, screen);
    println("{}", ed.columns());
    io::line_editor copy = ed;
    copy.set_columns(132);  // the other end said it widened
    println("{}", ed.columns());
    copy.set_columns(0);
    println("{}", ed.columns());
}
```

Output:

```text
80
132
2
```

## See also

- [set_columns](set_columns.md)
- [sgcl::io::line_editor](README.md)
