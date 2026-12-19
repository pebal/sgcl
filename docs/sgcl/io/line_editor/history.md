[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::history

```cpp
const vector<string>& history() const noexcept;
```

Returns the history, the oldest line first: the lines read (an empty one and one equal to the last left out) and those
added, at most `history_size` of them.

## Parameters

None.

## Return value

The lines.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys("a\ra\r\rb\r");
    io::buffer screen;
    io::line_editor ed(keys, screen);
    while (ed.read_line().value()) {
    }
    for (const string& line : ed.history()) {
        println("{}", line);
    }
}
```

Output:

```text
a
b
```

## See also

- [add_history](add_history.md)
- [clear_history](clear_history.md)
- [sgcl::io::line_editor](README.md)
