[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::line_editor

```cpp
line_editor(const line_editor_options& options = {}) noexcept;                // (1)
line_editor(const io::reader& in, const io::writer& out, int columns = 80,    // (2)
            const line_editor_options& options = {});
line_editor(const line_editor& other) noexcept;                               // (3), implicitly declared
```

1. The program's terminal: the keys from the standard input, the screen to the standard output; each read puts the
   terminal in raw mode and gives it back, and reads its width.
2. A terminal at the other end of two streams: an SSH session's channel, a pty's master, `columns` wide; nothing is
   asked of a terminal here.
3. A copy: the same editor, its history shared.

## Parameters

| Parameter | Description |
|---|---|
| `options` | the completion, the columns of a character, the size of the history |
| `in` | the keys |
| `out` | the screen |
| `columns` | the width of the terminal |
| `other` | another editor |

## Complexity

Constant.

## Exceptions

- (1), (3) None.
- (2) `std::invalid_argument` when `in` is an empty reader or `out` an empty writer (default-constructed, or made of
  an empty stream or a null pointer), `in` checked first; nothing is made.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::line_editor terminal;  // the program's own
    io::buffer keys("ls -l\r");
    io::buffer screen;
    io::line_editor remote(keys, screen, 120);
    println("{}", *remote.read_line("$ ").value());
}
```

Output:

```text
ls -l
```

## See also

- [line_editor_options](../line_editor_options.md)
- [sgcl::io::line_editor](README.md)
