[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::add_history

```cpp
void add_history(const string& line);
```

Adds a line to the history, as Enter adds one: an empty line and one equal to the last are left out, and the oldest goes
when the history is full. A history saved by the program is put back so. An entry longer than the longest line the
editor takes, 65536 characters, throws `std::invalid_argument` and the history stays as it was: Up would make it a line
past that limit. Characters are counted as the editor reads them: a UTF-8 sequence is one, and so is a byte that begins
none (read as U+FFFD); an entry of at most 65536 bytes is always taken.

## Parameters

| Parameter | Description |
|---|---|
| `line` | the line |

## Return value

None.

## Complexity

Linear in the line at most (compared with the last entry, and counted when it has more than 65536 bytes); linear in the
history when it drops its oldest.

## Exceptions

`std::invalid_argument` when `line` has more than 65536 characters; the history stays as it was.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys("\x1b[A\r");  // Up, then Enter
    io::buffer screen;
    io::line_editor ed(keys, screen);
    ed.add_history("make test");
    println("{}", *ed.read_line().value());
}
```

Output:

```text
make test
```

## See also

- [history](history.md)
- [sgcl::io::line_editor](README.md)
