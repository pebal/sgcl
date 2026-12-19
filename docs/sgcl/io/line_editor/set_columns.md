[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::set_columns

```cpp
void set_columns(int columns) noexcept;
```

Sets the width of the terminal at the other end of the streams: when it says it changed (an SSH session's
`window-change`). The program's own terminal is asked at each read.

## Parameters

| Parameter | Description |
|---|---|
| `columns` | the width |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys("0123456789\r");
    io::buffer screen;
    io::line_editor ed(keys, screen);
    ed.set_columns(8);  // narrower than the line: it scrolls
    println("{}", *ed.read_line("> ").value());
}
```

Output:

```text
0123456789
```

## See also

- [(constructor)](line_editor.md)
- [sgcl::io::line_editor](README.md)
